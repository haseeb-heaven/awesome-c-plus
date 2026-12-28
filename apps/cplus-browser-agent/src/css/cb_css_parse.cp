/* cb_css_parse.cp — CSS stylesheet parser, inline style parsing and
 * shorthand expansion.
 *
 * Rules are stored in the frozen flat representation from cb_css.hp:
 *   CbStylesheet.rules[]    flat rule table
 *   CbStylesheet.decls[]    flat declaration table
 *   CbStylesheet.selectors[] flat selector table (text lives in sheet->arena)
 * Selector lists are validated by the selector compiler; an invalid selector
 * invalidates its whole rule (CSS rule semantics) and sets sheet->has_errors.
 * @media blocks attach the query text to every nested rule; @import,
 * @charset, @namespace, @font-face, @keyframes and unknown at-rules are
 * skipped while keeping the parser in sync.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cb_css_internal.hp"

/* ------------------------------------------------------------------ */
/* Low-level scanners                                                  */
/* ------------------------------------------------------------------ */

static size_t skip_ws_comments(const char *s, size_t len, size_t i) {
    while (i < len) {
        if (cb_css__is_ws((unsigned char)s[i])) {
            i++;
        } else if (s[i] == '/' && i + 1 < len && s[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '/')) j++;
            i = (j + 1 < len) ? j + 2 : len;
        } else {
            break;
        }
    }
    return i;
}

/* Scans from i to the next top-level occurrence of one of `stops`. Returns
 * len when not found. Handles strings, comments, parens/brackets. */
static size_t scan_to_top(const char *s, size_t len, size_t i, const char *stops) {
    int quote = 0;
    int depth = 0;
    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        if (c == '/' && i + 1 < len && s[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '/')) j++;
            i = (j + 1 < len) ? j + 2 : len;
            continue;
        }
        if (quote) {
            if (c == '\\' && i + 1 < len) {
                i += 2;
                continue;
            }
            if (c == (unsigned char)quote) quote = 0;
            i++;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            i++;
            continue;
        }
        if (c == '(' || c == '[') {
            depth++;
            i++;
            continue;
        }
        if (c == ')' || c == ']') {
            if (depth > 0) depth--;
            i++;
            continue;
        }
        if (depth == 0 && strchr(stops, (int)c) != NULL) return i;
        i++;
    }
    return len;
}

/* Position of the '}' matching a '{' at `open`. Returns len when unbalanced. */
static size_t find_matching_brace(const char *s, size_t len, size_t open) {
    int depth = 1;
    size_t i = open + 1;
    int quote = 0;
    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        if (c == '/' && i + 1 < len && s[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '/')) j++;
            i = (j + 1 < len) ? j + 2 : len;
            continue;
        }
        if (quote) {
            if (c == '\\' && i + 1 < len) {
                i += 2;
                continue;
            }
            if (c == (unsigned char)quote) quote = 0;
            i++;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            i++;
            continue;
        }
        if (c == '{') depth++;
        else if (c == '}') {
            depth--;
            if (depth == 0) return i;
        }
        i++;
    }
    return len;
}

/* ------------------------------------------------------------------ */
/* Interning helpers                                                   */
/* ------------------------------------------------------------------ */

uint32_t cb_css__intern_slice(CbIntern *intern, const char *s, size_t len) {
    uint32_t a = 0;
    uint32_t l = 0;
    if (!intern || !s) return 0;
    cb_css__trim_range(s, len, &a, &l);
    return cb_intern_getn(intern, s + a, l);
}

uint32_t cb_css__intern_lower_slice(CbIntern *intern, const char *s, size_t len) {
    char stack[128];
    char *buf = stack;
    uint32_t a = 0;
    uint32_t l = 0;
    uint32_t i;
    uint32_t id;
    if (!intern || !s) return 0;
    cb_css__trim_range(s, len, &a, &l);
    if (l + 1 > sizeof(stack)) {
        buf = (char *)malloc(l + 1);
        if (!buf) return 0;
    }
    for (i = 0; i < l; i++) {
        unsigned char c = (unsigned char)s[a + i];
        if (c >= 'A' && c <= 'Z') buf[i] = (char)(c - 'A' + 'a');
        else buf[i] = (char)c;
    }
    buf[l] = 0;
    id = cb_intern_getn(intern, buf, l);
    if (buf != stack) free(buf);
    return id;
}

/* ------------------------------------------------------------------ */
/* Stylesheet lifecycle                                                */
/* ------------------------------------------------------------------ */

int cb_css_stylesheet_init(CbStylesheet *sheet, CbIntern *intern, uint32_t origin) {
    if (!sheet || !intern) return -1;
    memset(sheet, 0, sizeof(*sheet));
    if (cb_arena_init(&sheet->arena, 1024) != 0) return -1;
    sheet->intern = intern;
    sheet->origin = origin;
    sheet->next_order = 0;
    sheet->has_errors = 0;
    return 0;
}

void cb_css_stylesheet_drop(CbStylesheet *sheet) {
    if (!sheet) return;
    cb_arena_drop(&sheet->arena);
    free(sheet->rules);
    free(sheet->decls);
    free(sheet->selectors);
    memset(sheet, 0, sizeof(*sheet));
}

static int ensure_rule_cap(CbStylesheet *s) {
    if (s->rule_count == s->rule_capacity) {
        uint32_t cap = s->rule_capacity ? s->rule_capacity * 2 : 16;
        CbCssRule *g = (CbCssRule *)realloc(s->rules, (size_t)cap * sizeof(CbCssRule));
        if (!g) return -1;
        s->rules = g;
        s->rule_capacity = cap;
    }
    return 0;
}

static int ensure_decl_cap(CbStylesheet *s) {
    if (s->decl_count == s->decl_capacity) {
        uint32_t cap = s->decl_capacity ? s->decl_capacity * 2 : 32;
        CbCssDecl *g = (CbCssDecl *)realloc(s->decls, (size_t)cap * sizeof(CbCssDecl));
        if (!g) return -1;
        s->decls = g;
        s->decl_capacity = cap;
    }
    return 0;
}

static int ensure_sel_cap(CbStylesheet *s) {
    if (s->selector_count == s->selector_capacity) {
        uint32_t cap = s->selector_capacity ? s->selector_capacity * 2 : 16;
        CbSelector *g = (CbSelector *)realloc(s->selectors, (size_t)cap * sizeof(CbSelector));
        if (!g) return -1;
        s->selectors = g;
        s->selector_capacity = cap;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Declaration lists                                                   */
/* ------------------------------------------------------------------ */

typedef struct CbDeclVec {
    CbCssDecl *items;
    uint32_t count;
    uint32_t cap;
} CbDeclVec;

static int decl_push(CbDeclVec *v, uint32_t prop, uint32_t value, uint32_t flags) {
    if (v->count == v->cap) {
        uint32_t ncap = v->cap ? v->cap * 2 : 8;
        CbCssDecl *g = (CbCssDecl *)realloc(v->items, (size_t)ncap * sizeof(CbCssDecl));
        if (!g) return -1;
        v->items = g;
        v->cap = ncap;
    }
    v->items[v->count].prop = prop;
    v->items[v->count].value = value;
    v->items[v->count].flags = flags;
    v->count++;
    return 0;
}

/* Validates and lowercases a property name; writes into buf (NUL-terminated).
 * Returns 1 when valid. Custom properties (--x) keep their case. */
static int normalize_prop(const char *s, size_t len, char *buf, size_t cap, int *out_len) {
    size_t i;
    int custom = 0;
    if (len == 0 || len + 1 > cap) return 0;
    if (len >= 2 && s[0] == '-' && s[1] == '-') {
        custom = 1;
    } else {
        unsigned char c = (unsigned char)s[0];
        int ok_start = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80 ||
                       c == '-';
        if (!ok_start) return 0;
    }
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        int ok;
        if (c >= 'A' && c <= 'Z') {
            buf[i] = custom ? (char)c : (char)(c - 'A' + 'a');
            ok = 1;
        } else {
            buf[i] = (char)c;
            ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                 c >= 0x80 || c == '\\';
        }
        if (!ok) return 0;
    }
    buf[len] = 0;
    *out_len = (int)len;
    return 1;
}

/* Strips a trailing `!important` (case-insensitive, whitespace allowed). */
static void strip_important(const char *s, size_t len, size_t *out_len, int *out_important) {
    size_t b = len;
    size_t k;
    *out_important = 0;
    while (b > 0 && cb_css__is_ws((unsigned char)s[b - 1])) b--;
    if (b < 9) {
        *out_len = b;
        return;
    }
    k = b;
    while (k > 0 && (((unsigned char)s[k - 1] >= 'a' && (unsigned char)s[k - 1] <= 'z') ||
                     ((unsigned char)s[k - 1] >= 'A' && (unsigned char)s[k - 1] <= 'Z')))
        k--;
    if (b - k != 9 || !cb_css__ieqn(s + k, 9, "important", 9)) {
        *out_len = b;
        return;
    }
    {
        size_t bang = k;
        while (bang > 0 && cb_css__is_ws((unsigned char)s[bang - 1])) bang--;
        if (bang == 0 || s[bang - 1] != '!') {
            *out_len = b;
            return;
        }
        *out_important = 1;
        b = bang - 1;
        while (b > 0 && cb_css__is_ws((unsigned char)s[b - 1])) b--;
        *out_len = b;
    }
}

static int parse_decl_list_raw(const char *s, size_t len, CbIntern *intern, CbDeclVec *out) {
    CbDeclVec vec;
    size_t pos = 0;
    memset(&vec, 0, sizeof(CbDeclVec));
    if (out) {
        out->items = NULL;
        out->count = 0;
        out->cap = 0;
    }
    if (!intern) return -1;
    while (pos <= len) {
        size_t seg_start = pos;
        size_t seg_end;
        size_t i = pos;
        int quote = 0;
        int depth = 0;
        while (i < len) {
            unsigned char c = (unsigned char)s[i];
            if (c == '/' && i + 1 < len && s[i + 1] == '*') {
                size_t j = i + 2;
                while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '/')) j++;
                i = (j + 1 < len) ? j + 2 : len;
                continue;
            }
            if (quote) {
                if (c == '\\' && i + 1 < len) {
                    i += 2;
                    continue;
                }
                if (c == (unsigned char)quote) quote = 0;
                i++;
                continue;
            }
            if (c == '"' || c == '\'') {
                quote = c;
                i++;
                continue;
            }
            if (c == '(' || c == '[' || c == '{') depth++;
            else if (c == ')' || c == ']' || c == '}') {
                if (depth > 0) depth--;
            } else if (c == ';' && depth == 0) {
                break;
            }
            i++;
        }
        seg_end = i;
        /* Trim + skip empty */
        {
            size_t a = seg_start;
            size_t b = seg_end;
            int colon = -1;
            size_t j;
            int q2 = 0;
            int d2 = 0;
            while (a < b && cb_css__is_ws((unsigned char)s[a])) a++;
            while (b > a && cb_css__is_ws((unsigned char)s[b - 1])) b--;
            if (a < b) {
                for (j = a; j < b; j++) {
                    unsigned char c = (unsigned char)s[j];
                    if (c == '/' && j + 1 < b && s[j + 1] == '*') {
                        size_t k = j + 2;
                        while (k + 1 < b && !(s[k] == '*' && s[k + 1] == '/')) k++;
                        j = (k + 1 < b) ? k + 1 : b;
                        continue;
                    }
                    if (q2) {
                        if (c == '\\' && j + 1 < b) {
                            j++;
                            continue;
                        }
                        if (c == (unsigned char)q2) q2 = 0;
                        continue;
                    }
                    if (c == '"' || c == '\'') {
                        q2 = c;
                        continue;
                    }
                    if (c == '(' || c == '[') d2++;
                    else if (c == ')' || c == ']') {
                        if (d2 > 0) d2--;
                    } else if (c == ':' && d2 == 0) {
                        colon = (int)j;
                        break;
                    }
                }
                if (colon >= 0) {
                    size_t pa = a;
                    size_t pb = (size_t)colon;
                    size_t va = (size_t)colon + 1;
                    size_t vb = b;
                    char propbuf[128];
                    int proplen = 0;
                    int important = 0;
                    while (pa < pb && cb_css__is_ws((unsigned char)s[pa])) pa++;
                    while (pb > pa && cb_css__is_ws((unsigned char)s[pb - 1])) pb--;
                    while (va < vb && cb_css__is_ws((unsigned char)s[va])) va++;
                    while (vb > va && cb_css__is_ws((unsigned char)s[vb - 1])) vb--;
                    if (pb > pa && normalize_prop(s + pa, pb - pa, propbuf, sizeof(propbuf), &proplen)) {
                        size_t vlen2 = vb - va;
                        strip_important(s + va, vlen2, &vlen2, &important);
                        while (vlen2 > 0 && cb_css__is_ws((unsigned char)s[va + vlen2 - 1])) vlen2--;
                        if (vlen2 > 0) {
                            uint32_t pid = cb_intern_getn(intern, propbuf, (size_t)proplen);
                            uint32_t vid = cb_intern_getn(intern, s + va, vlen2);
                            if (decl_push(&vec, pid, vid, important ? CB_DECL_IMPORTANT : 0) != 0) {
                                free(vec.items);
                                return -1;
                            }
                        }
                    }
                }
            }
        }
        if (i >= len) break;
        pos = i + 1;
    }
    if (out) {
        *out = vec;
    } else {
        free(vec.items);
    }
    return 0;
}

int cb_css__parse_inline_decls(const char *text, size_t len, CbIntern *intern, CbDeclList *out) {
    CbDeclVec vec;
    if (out) {
        out->items = NULL;
        out->count = 0;
    }
    if (!text) return 0;
    memset(&vec, 0, sizeof(CbDeclVec));
    if (parse_decl_list_raw(text, len, intern, &vec) != 0) return -1;
    if (out) {
        out->items = vec.items;
        out->count = vec.count;
    }
    return 0;
}

void cb_css__free_decls(CbCssDecl *decls) { free(decls); }

/* ------------------------------------------------------------------ */
/* Selector-list and rule parsing                                      */
/* ------------------------------------------------------------------ */

static int append_selector(CbStylesheet *sheet, const char *seltext, uint32_t sel_len) {
    uint32_t spec = 0;
    uint32_t flags = 0;
    uint32_t tid;
    uint32_t arena_off;
    unsigned char *p;
    if (sel_len == 0) return -1;
    if (cb_css__sel_validate(seltext, sel_len, &spec, &flags) != 0) return -1;
    if (ensure_sel_cap(sheet) != 0) return -1;
    p = (unsigned char *)cb_arena_alloc(&sheet->arena, (size_t)sel_len + 1, 1);
    if (!p) return -1;
    memcpy(p, seltext, sel_len);
    p[sel_len] = 0;
    arena_off = (uint32_t)(sheet->arena.used - (sel_len + 1));
    tid = cb_css__sel_intern_text(seltext, sel_len);
    sheet->selectors[sheet->selector_count].offset = arena_off;
    sheet->selectors[sheet->selector_count].length = sel_len;
    sheet->selectors[sheet->selector_count].specificity = spec;
    sheet->selectors[sheet->selector_count].flags =
        (flags & CB_SEL__FLAGS_MASK) | (tid << CB_SEL__ID_SHIFT);
    sheet->selector_count++;
    return 0;
}

static int parse_decl_block_into_sheet(CbStylesheet *sheet, const char *s, size_t start, size_t end) {
    CbDeclVec vec;
    uint32_t i;
    memset(&vec, 0, sizeof(CbDeclVec));
    if (parse_decl_list_raw(s + start, end - start, sheet->intern, &vec) != 0) return -1;
    for (i = 0; i < vec.count; i++) {
        if (ensure_decl_cap(sheet) != 0) {
            free(vec.items);
            return -1;
        }
        sheet->decls[sheet->decl_count++] = vec.items[i];
    }
    free(vec.items);
    return 0;
}

static int parse_rules_block(CbStylesheet *sheet, const char *text, size_t start, size_t end,
                             uint32_t media_id);

static uint32_t combine_media(CbStylesheet *sheet, uint32_t outer, const char *q, size_t qlen) {
    uint32_t a = 0;
    uint32_t l = 0;
    uint32_t id;
    cb_css__trim_range(q, qlen, &a, &l);
    if (l == 0) {
        if (outer != 0) {
            const char *os = cb_intern_str(sheet->intern, outer);
            return cb_intern_get(sheet->intern, os ? os : "");
        }
        return 0;
    }
    if (outer == 0) {
        if (l == 3 && cb_css__ieqn(q + a, l, "all", 3)) return 0;
        return cb_intern_getn(sheet->intern, q + a, l);
    }
    {
        const char *os = cb_intern_str(sheet->intern, outer);
        size_t ol = cb_intern_len(sheet->intern, outer);
        char buf[512];
        if (ol + l + 16 >= sizeof(buf)) return cb_intern_getn(sheet->intern, q + a, l);
        memcpy(buf, "(", 1);
        memcpy(buf + 1, os, ol);
        memcpy(buf + 1 + ol, ") and (", 7);
        memcpy(buf + 8 + ol, q + a, l);
        buf[8 + ol + l] = ')';
        id = cb_intern_getn(sheet->intern, buf, 9 + ol + l);
        return id;
    }
}

static int handle_at_rule(CbStylesheet *sheet, const char *text, size_t len, size_t *pos,
                          uint32_t media_id) {
    size_t i = *pos + 1;
    size_t kw_start = i;
    size_t kw_end;
    size_t prelude_start;
    size_t stop;
    const char *kw;
    size_t kw_len;
    while (i < len && ((text[i] >= 'a' && text[i] <= 'z') || (text[i] >= 'A' && text[i] <= 'Z') ||
                       (text[i] >= '0' && text[i] <= '9') || text[i] == '-' || text[i] == '_'))
        i++;
    kw_start = *pos + 1;
    kw_end = i;
    kw = text + kw_start;
    kw_len = kw_end - kw_start;
    prelude_start = skip_ws_comments(text, len, i);
    stop = scan_to_top(text, len, prelude_start, ";{");
    if (stop >= len) {
        *pos = len;
        return 0;
    }
    if (text[stop] == ';') {
        /* @import, @charset, @namespace, unknown statement at-rules: skip. */
        *pos = stop + 1;
        return 0;
    }
    {
        size_t close = find_matching_brace(text, len, stop);
        size_t block_start = stop + 1;
        size_t block_end = close < len ? close : len;
        if (close >= len) sheet->has_errors = 1;
        *pos = close < len ? close + 1 : len;
        if (kw_len == 5 && cb_css__ieqn(kw, kw_len, "media", 5)) {
            uint32_t combined = combine_media(sheet, media_id, text + prelude_start,
                                              stop - prelude_start);
            if (parse_rules_block(sheet, text, block_start, block_end, combined) != 0) return -1;
        } else if (kw_len == 8 && cb_css__ieqn(kw, kw_len, "supports", 8)) {
            /* Static engine cannot evaluate @supports queries; skip its block. */
        }
        return 0;
    }
}

static int emit_rule(CbStylesheet *sheet, const char *text, size_t prelude_start, size_t prelude_end,
                     size_t block_start, size_t block_end, uint32_t media_id) {
    CbCssSlice ranges[128];
    int nseg;
    int i;
    uint32_t sel_start;
    uint32_t decl_start;
    uint32_t decl_before;
    uint32_t order;
    if (prelude_end <= prelude_start) return 0;
    nseg = cb_css__split_commas(text + prelude_start, prelude_end - prelude_start, ranges, 128);
    if (nseg <= 0) return 0;
    /* Validate all selectors first: one invalid selector drops the rule. */
    for (i = 0; i < nseg; i++) {
        uint32_t a = 0;
        uint32_t l = 0;
        uint32_t spec = 0;
        uint32_t flags = 0;
        int bad = 0;
        cb_css__trim_range(text + prelude_start + ranges[i].start, ranges[i].len, &a, &l);
        if (l == 0) {
            bad = 1;
        } else if (cb_css__sel_validate(text + prelude_start + ranges[i].start + a, l, &spec,
                                        &flags) != 0) {
            bad = 1;
        }
        if (bad) {
            sheet->has_errors = 1;
            return 0;
        }
    }
    sel_start = sheet->selector_count;
    for (i = 0; i < nseg; i++) {
        uint32_t a = 0;
        uint32_t l = 0;
        cb_css__trim_range(text + prelude_start + ranges[i].start, ranges[i].len, &a, &l);
        if (append_selector(sheet, text + prelude_start + ranges[i].start + a, l) != 0) return -1;
    }
    decl_before = sheet->decl_count;
    if (parse_decl_block_into_sheet(sheet, text, block_start, block_end) != 0) return -1;
    if (sheet->decl_count == decl_before) {
        /* Empty rule: drop it (keeping the parsed selectors is harmless). */
        sheet->selector_count = sel_start;
        return 0;
    }
    decl_start = decl_before;
    if (ensure_rule_cap(sheet) != 0) return -1;
    order = sheet->next_order++;
    sheet->rules[sheet->rule_count].selector_offset = sel_start;
    sheet->rules[sheet->rule_count].selector_count = sheet->selector_count - sel_start;
    sheet->rules[sheet->rule_count].decl_offset = decl_start;
    sheet->rules[sheet->rule_count].decl_count = sheet->decl_count - decl_before;
    sheet->rules[sheet->rule_count].origin = sheet->origin;
    sheet->rules[sheet->rule_count].order = order;
    sheet->rules[sheet->rule_count].media = media_id;
    sheet->rule_count++;
    return 0;
}

static int parse_rules_block(CbStylesheet *sheet, const char *text, size_t start, size_t end,
                             uint32_t media_id) {
    size_t pos = start;
    while (pos < end) {
        pos = skip_ws_comments(text, end, pos);
        if (pos >= end) break;
        if (text[pos] == '@') {
            if (handle_at_rule(sheet, text, end, &pos, media_id) != 0) return -1;
            continue;
        }
        {
            size_t stop = scan_to_top(text, end, pos, "{;}");
            if (stop >= end) {
                sheet->has_errors = 1;
                break;
            }
            if (text[stop] != '{') {
                /* Stray declaration or garbage outside a rule: skip. */
                sheet->has_errors = 1;
                pos = stop + 1;
                continue;
            }
            {
                size_t close = find_matching_brace(text, end, stop);
                size_t block_start = stop + 1;
                size_t block_end = close < end ? close : end;
                if (close >= end) sheet->has_errors = 1;
                if (emit_rule(sheet, text, pos, stop, block_start, block_end, media_id) != 0)
                    return -1;
                pos = close < end ? close + 1 : end;
            }
        }
    }
    return 0;
}

int cb_css_parse(CbStylesheet *sheet, const char *text, size_t len) {
    if (!sheet || !text) return -1;
    if (!sheet->intern) {
        sheet->has_errors = 1;
        return -1;
    }
    return parse_rules_block(sheet, text, 0, len, 0);
}

int cb_css_parse_inline(CbStylesheet *sheet, const char *text, size_t len) {
    CbDeclVec decls;
    uint32_t count = 0;
    uint32_t i;
    uint32_t sel_index;
    uint32_t rule_index;
    uint32_t arena_off;
    static const char SYNTH[] = "*";
    unsigned char *p;
    uint32_t tid;
    if (!sheet || !text) return -1;
    memset(&decls, 0, sizeof(CbDeclVec));
    if (parse_decl_list_raw(text, len, sheet->intern, &decls) != 0) return -1;
    count = decls.count;
    if (ensure_sel_cap(sheet) != 0 || ensure_rule_cap(sheet) != 0) {
        free(decls.items);
        return -1;
    }
    p = (unsigned char *)cb_arena_alloc(&sheet->arena, 2, 1);
    if (!p) {
        free(decls.items);
        return -1;
    }
    p[0] = '*';
    p[1] = 0;
    arena_off = (uint32_t)(sheet->arena.used - 2);
    tid = cb_css__sel_intern_text(SYNTH, 1);
    sel_index = sheet->selector_count;
    sheet->selectors[sel_index].offset = arena_off;
    sheet->selectors[sel_index].length = 1;
    sheet->selectors[sel_index].specificity = 0;
    sheet->selectors[sel_index].flags =
        (CB_SEL_INVALID & 0) | (tid << CB_SEL__ID_SHIFT);
    /* Mark the synthetic selector so generic matching never applies it to
     * every node: origin CB_ORIGIN_INLINE and the sentinel high flag bit are
     * handled by the cascade, which parses style attributes per node. */
    sheet->selector_count++;
    for (i = 0; i < count; i++) {
        if (ensure_decl_cap(sheet) != 0) {
            free(decls.items);
            return -1;
        }
        sheet->decls[sheet->decl_count++] = decls.items[i];
    }
    free(decls.items);
    rule_index = sheet->rule_count;
    sheet->rules[rule_index].selector_offset = sel_index;
    sheet->rules[rule_index].selector_count = 1;
    sheet->rules[rule_index].decl_offset = sheet->decl_count - count;
    sheet->rules[rule_index].decl_count = count;
    sheet->rules[rule_index].origin = CB_ORIGIN_INLINE;
    sheet->rules[rule_index].order = sheet->next_order++;
    sheet->rules[rule_index].media = 0;
    sheet->rule_count++;
    return (int)rule_index;
}

/* ------------------------------------------------------------------ */
/* Shorthand expansion                                                 */
/* ------------------------------------------------------------------ */

static int lh_emit(CbLonghandVec *out, CbIntern *intern, const char *prop, const char *value,
                   size_t vlen) {
    uint32_t pid;
    uint32_t vid;
    uint32_t a = 0;
    uint32_t l = 0;
    cb_css__trim_range(value, vlen, &a, &l);
    pid = cb_intern_get(intern, prop);
    vid = l > 0 ? cb_intern_getn(intern, value + a, l) : cb_intern_get(intern, "");
    if (out->count == out->capacity) {
        uint32_t ncap = out->capacity ? out->capacity * 2 : 16;
        CbLonghand *g = (CbLonghand *)realloc(out->items, (size_t)ncap * sizeof(CbLonghand));
        if (!g) return -1;
        out->items = g;
        out->capacity = ncap;
    }
    out->items[out->count].prop = pid;
    out->items[out->count].value = vid;
    out->count++;
    return 0;
}

static int lh_emit_slice(CbLonghandVec *out, CbIntern *intern, const char *prop, const char *vbase,
                         const CbCssSlice *sl) {
    return lh_emit(out, intern, prop, vbase + sl->start, sl->len);
}

static int is_repeat_word(const char *s, size_t len) {
    static const char *words[] = {"repeat", "no-repeat", "repeat-x", "repeat-y", "space",
                                  "round", NULL};
    int i;
    for (i = 0; words[i]; i++) {
        if (cb_css__ieqn(s, len, words[i], strlen(words[i]))) return 1;
    }
    return 0;
}

static int is_font_size_word(const char *s, size_t len) {
    static const char *words[] = {"xx-small", "x-small", "small", "medium", "large", "x-large",
                                  "xx-large", "xxx-large", "smaller", "larger", NULL};
    int i;
    for (i = 0; words[i]; i++) {
        if (cb_css__ieqn(s, len, words[i], strlen(words[i]))) return 1;
    }
    return 0;
}

static void emit_four_named(CbLonghandVec *out, CbIntern *intern, const char *vbase,
                            const CbCssSlice *parts, int nparts, const char *n0, const char *n1,
                            const char *n2, const char *n3) {
    const CbCssSlice *t;
    const CbCssSlice *r;
    const CbCssSlice *b;
    const CbCssSlice *l;
    if (nparts <= 0) return;
    t = r = b = l = &parts[0];
    if (nparts == 2) {
        r = l = &parts[1];
    } else if (nparts == 3) {
        r = l = &parts[1];
        b = &parts[2];
    } else if (nparts >= 4) {
        r = &parts[1];
        b = &parts[2];
        l = &parts[3];
    }
    lh_emit_slice(out, intern, n0, vbase, t);
    lh_emit_slice(out, intern, n1, vbase, r);
    lh_emit_slice(out, intern, n2, vbase, b);
    lh_emit_slice(out, intern, n3, vbase, l);
}

static void apply_four_sides(CbLonghandVec *out, CbIntern *intern, const char *base_prop,
                             const char *vbase, const CbCssSlice *parts, int nparts) {
    char n[4][64];
    int i;
    static const char *sides[4] = {"top", "right", "bottom", "left"};
    for (i = 0; i < 4; i++) snprintf(n[i], sizeof(n[i]), "%s-%s", base_prop, sides[i]);
    emit_four_named(out, intern, vbase, parts, nparts, n[0], n[1], n[2], n[3]);
}

static int is_color_word(const char *s, size_t len) {
    CbColor c;
    return cb_css__parse_color(s, len, &c);
}

static int is_border_style_word(const char *s, size_t len) {
    static const char *words[] = {"none", "hidden", "dotted", "dashed", "solid", "double",
                                  "groove", "ridge", "inset", "outset", NULL};
    int i;
    for (i = 0; words[i]; i++) {
        if (cb_css__ieqn(s, len, words[i], strlen(words[i]))) return 1;
    }
    return 0;
}

static int is_width_word(const char *s, size_t len) {
    return cb_css__ieqn(s, len, "thin", 4) || cb_css__ieqn(s, len, "medium", 6) ||
           cb_css__ieqn(s, len, "thick", 5);
}

static int emit_border_side(CbLonghandVec *out, CbIntern *intern, const char *side,
                            const char *vbase, const CbCssSlice *parts, int nparts) {
    CbCssSlice w;
    CbCssSlice st;
    CbCssSlice co;
    int have_w = 0, have_st = 0, have_co = 0;
    int i;
    char pname[64];
    float px, pct, num;
    for (i = 0; i < nparts; i++) {
        const char *p = vbase + parts[i].start;
        size_t pl = parts[i].len;
        if (!have_st && is_border_style_word(p, pl)) {
            st = parts[i];
            have_st = 1;
        } else if (!have_w && (is_width_word(p, pl) ||
                               cb_css__parse_len(p, pl, 16.0f, 16.0f, 0.0f, 0.0f, &px, &pct, &num))) {
            w = parts[i];
            have_w = 1;
        } else if (!have_co && is_color_word(p, pl)) {
            co = parts[i];
            have_co = 1;
        }
    }
    snprintf(pname, sizeof(pname), "border-%s-width", side);
    if (have_w) lh_emit_slice(out, intern, pname, vbase, &w);
    else lh_emit(out, intern, pname, "medium", 6);
    snprintf(pname, sizeof(pname), "border-%s-style", side);
    if (have_st) lh_emit_slice(out, intern, pname, vbase, &st);
    else lh_emit(out, intern, pname, "none", 4);
    snprintf(pname, sizeof(pname), "border-%s-color", side);
    if (have_co) lh_emit_slice(out, intern, pname, vbase, &co);
    else lh_emit(out, intern, pname, "currentcolor", 12);
    return 0;
}

static int expand_flex(CbIntern *intern, const CbCssSlice *parts, int nparts, const char *vbase,
                       CbLonghandVec *out) {
    int i;
    CbCssSlice grow;
    CbCssSlice shrink;
    CbCssSlice basis;
    int have_basis = 0;
    int have_grow = 0;
    int have_shrink = 0;
    if (nparts == 1 && cb_css__ieqn(vbase + parts[0].start, parts[0].len, "none", 4)) {
        lh_emit(out, intern, "flex-grow", "0", 1);
        lh_emit(out, intern, "flex-shrink", "0", 1);
        lh_emit(out, intern, "flex-basis", "auto", 4);
        return 0;
    }
    if (nparts == 1 && cb_css__ieqn(vbase + parts[0].start, parts[0].len, "auto", 4)) {
        lh_emit(out, intern, "flex-grow", "1", 1);
        lh_emit(out, intern, "flex-shrink", "1", 1);
        lh_emit(out, intern, "flex-basis", "auto", 4);
        return 0;
    }
    for (i = 0; i < nparts; i++) {
        const char *p = vbase + parts[i].start;
        size_t pl = parts[i].len;
        float num = 0.0f;
        size_t used = 0;
        int is_num = cb_css__scan_number(p, pl, &num, &used) && used == pl;
        if (is_num && !have_grow) {
            grow = parts[i];
            have_grow = 1;
        } else if (is_num && have_grow && !have_shrink) {
            shrink = parts[i];
            have_shrink = 1;
        } else {
            basis = parts[i];
            have_basis = 1;
        }
    }
    if (have_grow) lh_emit_slice(out, intern, "flex-grow", vbase, &grow);
    else lh_emit(out, intern, "flex-grow", "1", 1);
    if (have_shrink) lh_emit_slice(out, intern, "flex-shrink", vbase, &shrink);
    else lh_emit(out, intern, "flex-shrink", "1", 1);
    if (have_basis) {
        lh_emit_slice(out, intern, "flex-basis", vbase, &basis);
    } else if (have_grow || have_shrink) {
        lh_emit(out, intern, "flex-basis", "0%", 2);
    } else {
        lh_emit(out, intern, "flex-basis", "auto", 4);
    }
    return 0;
}

static int expand_font(CbIntern *intern, const CbCssSlice *parts, int nparts, const char *vbase,
                       CbLonghandVec *out) {
    int i;
    int size_i = -1;
    size_t size_part_len = 0;
    const char *style = "normal";
    const char *weight = "normal";
    const char *variant = "normal";
    for (i = 0; i < nparts; i++) {
        const char *p = vbase + parts[i].start;
        size_t pl = parts[i].len;
        size_t left = pl;
        size_t j;
        float px2, pct2, num2;
        for (j = 0; j < pl; j++) {
            if (p[j] == '/') {
                left = j;
                break;
            }
        }
        if (is_font_size_word(p, left)) {
            size_i = i;
            size_part_len = left;
            break;
        }
        if (cb_css__parse_len(p, left, 16.0f, 16.0f, 0.0f, 0.0f, &px2, &pct2, &num2) &&
            (pct2 != 0.0f || px2 != 0.0f || (num2 == 0.0f))) {
            size_i = i;
            size_part_len = left;
            break;
        }
    }
    if (size_i < 0) return 0;
    for (i = 0; i < size_i; i++) {
        const char *p = vbase + parts[i].start;
        size_t pl = parts[i].len;
        if (cb_css__ieqn(p, pl, "italic", 6) || cb_css__ieqn(p, pl, "oblique", 7)) style = "italic";
        else if (cb_css__ieqn(p, pl, "small-caps", 10)) variant = "small-caps";
        else if (cb_css__ieqn(p, pl, "bold", 4) || cb_css__ieqn(p, pl, "bolder", 6) ||
                 cb_css__ieqn(p, pl, "lighter", 7))
            weight = "bold";
        else if (cb_css__ieqn(p, pl, "normal", 6)) {
        } else {
            weight = "bold";
        }
    }
    lh_emit(out, intern, "font-style", style, strlen(style));
    lh_emit(out, intern, "font-variant", variant, strlen(variant));
    lh_emit(out, intern, "font-weight", weight, strlen(weight));
    {
        CbCssSlice s = parts[size_i];
        const char *sv = vbase + s.start;
        size_t sl = s.len;
        if (sl > size_part_len) {
            lh_emit(out, intern, "font-size", sv, size_part_len);
            lh_emit(out, intern, "line-height", sv + size_part_len + 1,
                    sl - size_part_len - 1);
        } else {
            lh_emit_slice(out, intern, "font-size", vbase, &s);
        }
    }
    if (size_i + 1 < nparts) {
        size_t start_char = parts[size_i + 1].start;
        size_t end_char = parts[nparts - 1].start + parts[nparts - 1].len;
        lh_emit(out, intern, "font-family", vbase + start_char, end_char - start_char);
    }
    return 0;
}

int cb_css__expand_decl(CbIntern *intern, uint32_t prop, const char *value, size_t len,
                        CbLonghandVec *out) {
    const char *name;
    CbCssSlice parts[16];
    int nparts;
    if (!intern) return -1;
    name = cb_intern_str(intern, prop);
    if (!name) name = "";
    nparts = cb_css__split_components(value, len, parts, 16);
    if (strcmp(name, "margin") == 0 || strcmp(name, "padding") == 0) {
        apply_four_sides(out, intern, name, value, parts, nparts);
        return 0;
    }
    if (strcmp(name, "inset") == 0) {
        apply_four_sides(out, intern, name, value, parts, nparts);
        return 0;
    }
    if (strcmp(name, "margin-block") == 0 || strcmp(name, "padding-block") == 0 ||
        strcmp(name, "inset-block") == 0 || strcmp(name, "margin-inline") == 0 ||
        strcmp(name, "padding-inline") == 0 || strcmp(name, "inset-inline") == 0) {
        int block = strstr(name, "block") != NULL;
        const char *suffix = strncmp(name, "margin", 6) == 0 ? "margin" :
                             strncmp(name, "padding", 7) == 0 ? "padding" : "";
        char first_name[64];
        char second_name[64];
        if (suffix[0]) {
            snprintf(first_name, sizeof(first_name), "%s-%s", suffix, block ? "top" : "left");
            snprintf(second_name, sizeof(second_name), "%s-%s", suffix, block ? "bottom" : "right");
        } else {
            snprintf(first_name, sizeof(first_name), "%s", block ? "top" : "left");
            snprintf(second_name, sizeof(second_name), "%s", block ? "bottom" : "right");
        }
        if (nparts >= 1) {
            lh_emit_slice(out, intern, first_name, value, &parts[0]);
            lh_emit_slice(out, intern, second_name, value,
                          nparts >= 2 ? &parts[1] : &parts[0]);
        }
        return 0;
    }
    if (strcmp(name, "margin-block-start") == 0 || strcmp(name, "margin-block-end") == 0 ||
        strcmp(name, "padding-block-start") == 0 || strcmp(name, "padding-block-end") == 0 ||
        strcmp(name, "inset-block-start") == 0 || strcmp(name, "inset-block-end") == 0 ||
        strcmp(name, "margin-inline-start") == 0 || strcmp(name, "margin-inline-end") == 0 ||
        strcmp(name, "padding-inline-start") == 0 || strcmp(name, "padding-inline-end") == 0 ||
        strcmp(name, "inset-inline-start") == 0 || strcmp(name, "inset-inline-end") == 0) {
        int is_block = strstr(name, "block") != NULL;
        int is_start = strstr(name, "-start") != NULL;
        const char *side = is_block ? (is_start ? "top" : "bottom") : (is_start ? "left" : "right");
        char pn[64];
        if (strncmp(name, "margin", 6) == 0) snprintf(pn, sizeof(pn), "margin-%s", side);
        else if (strncmp(name, "padding", 7) == 0) snprintf(pn, sizeof(pn), "padding-%s", side);
        else snprintf(pn, sizeof(pn), "%s", side);
        lh_emit(out, intern, pn, value, len);
        return 0;
    }
    if (strcmp(name, "border-width") == 0) {
        emit_four_named(out, intern, value, parts, nparts,
                        "border-top-width", "border-right-width", "border-bottom-width",
                        "border-left-width");
        return 0;
    }
    if (strcmp(name, "border-color") == 0 || strcmp(name, "border-style") == 0) {
        int i;
        const CbCssSlice *t;
        const CbCssSlice *r;
        const CbCssSlice *b;
        const CbCssSlice *l;
        const char *sides[4] = {"top", "right", "bottom", "left"};
        char pn[64];
        if (nparts <= 0) return 0;
        t = r = b = l = &parts[0];
        if (nparts == 2) r = l = &parts[1];
        else if (nparts == 3) {
            r = l = &parts[1];
            b = &parts[2];
        } else if (nparts >= 4) {
            r = &parts[1];
            b = &parts[2];
            l = &parts[3];
        }
        snprintf(pn, sizeof(pn), "border-%s-%s", sides[0],
                 strcmp(name, "border-color") == 0 ? "color" : "style");
        lh_emit_slice(out, intern, pn, value, t);
        snprintf(pn, sizeof(pn), "border-%s-%s", sides[1],
                 strcmp(name, "border-color") == 0 ? "color" : "style");
        lh_emit_slice(out, intern, pn, value, r);
        snprintf(pn, sizeof(pn), "border-%s-%s", sides[2],
                 strcmp(name, "border-color") == 0 ? "color" : "style");
        lh_emit_slice(out, intern, pn, value, b);
        snprintf(pn, sizeof(pn), "border-%s-%s", sides[3],
                 strcmp(name, "border-color") == 0 ? "color" : "style");
        lh_emit_slice(out, intern, pn, value, l);
        (void)i;
        return 0;
    }
    if (strcmp(name, "border") == 0) {
        emit_border_side(out, intern, "top", value, parts, nparts);
        emit_border_side(out, intern, "right", value, parts, nparts);
        emit_border_side(out, intern, "bottom", value, parts, nparts);
        emit_border_side(out, intern, "left", value, parts, nparts);
        return 0;
    }
    if (strcmp(name, "border-top") == 0 || strcmp(name, "border-right") == 0 ||
        strcmp(name, "border-bottom") == 0 || strcmp(name, "border-left") == 0) {
        emit_border_side(out, intern, name + 7, value, parts, nparts);
        return 0;
    }
    if (strcmp(name, "outline") == 0) {
        CbCssSlice w;
        CbCssSlice st;
        CbCssSlice co;
        int have_w = 0, have_st = 0, have_co = 0;
        int i;
        float px, pct, num;
        for (i = 0; i < nparts; i++) {
            const char *p = value + parts[i].start;
            size_t pl = parts[i].len;
            if (!have_st && is_border_style_word(p, pl)) {
                st = parts[i];
                have_st = 1;
            } else if (!have_w && (is_width_word(p, pl) ||
                                   cb_css__parse_len(p, pl, 16.0f, 16.0f, 0.0f, 0.0f, &px, &pct, &num))) {
                w = parts[i];
                have_w = 1;
            } else if (!have_co && is_color_word(p, pl)) {
                co = parts[i];
                have_co = 1;
            }
        }
        if (have_w) lh_emit_slice(out, intern, "outline-width", value, &w);
        else lh_emit(out, intern, "outline-width", "medium", 6);
        if (have_st) lh_emit_slice(out, intern, "outline-style", value, &st);
        else lh_emit(out, intern, "outline-style", "none", 4);
        if (have_co) lh_emit_slice(out, intern, "outline-color", value, &co);
        else lh_emit(out, intern, "outline-color", "currentcolor", 12);
        return 0;
    }
    if (strcmp(name, "border-radius") == 0) {
        const char *corners[4] = {"border-top-left-radius", "border-top-right-radius",
                                  "border-bottom-right-radius", "border-bottom-left-radius"};
        const CbCssSlice *s0, *s1, *s2, *s3;
        if (nparts <= 0) return 0;
        s0 = s1 = s2 = s3 = &parts[0];
        if (nparts == 2) s1 = s3 = &parts[1];
        else if (nparts == 3) {
            s1 = s3 = &parts[1];
            s2 = &parts[2];
        } else if (nparts >= 4) {
            s1 = &parts[1];
            s2 = &parts[2];
            s3 = &parts[3];
        }
        lh_emit_slice(out, intern, corners[0], value, s0);
        lh_emit_slice(out, intern, corners[1], value, s1);
        lh_emit_slice(out, intern, corners[2], value, s2);
        lh_emit_slice(out, intern, corners[3], value, s3);
        return 0;
    }
    if (strcmp(name, "background") == 0) {
        int i;
        int have_color = 0;
        float px, pct, num;
        for (i = 0; i < nparts; i++) {
            const char *p = value + parts[i].start;
            size_t pl = parts[i].len;
            if (!have_color && is_color_word(p, pl)) {
                lh_emit_slice(out, intern, "background-color", value, &parts[i]);
                have_color = 1;
            } else if (cb_css__ieqn(p, pl, "none", 4)) {
                lh_emit_slice(out, intern, "background-image", value, &parts[i]);
            } else if (pl > 4 && (cb_css__ieqn(p, 4, "url(", 4) ||
                                  cb_css__ieqn(p, 3, "url", 3) ||
                                  strstr(p, "gradient(") != NULL)) {
                lh_emit_slice(out, intern, "background-image", value, &parts[i]);
            } else if (is_repeat_word(p, pl)) {
                lh_emit_slice(out, intern, "background-repeat", value, &parts[i]);
            } else if (cb_css__ieqn(p, pl, "cover", 5) || cb_css__ieqn(p, pl, "contain", 7) ||
                       cb_css__ieqn(p, pl, "auto", 4) ||
                       cb_css__parse_len(p, pl, 16.0f, 16.0f, 0.0f, 0.0f, &px, &pct, &num)) {
                lh_emit_slice(out, intern, "background-size", value, &parts[i]);
            } else {
                lh_emit_slice(out, intern, "background-position", value, &parts[i]);
            }
        }
        return 0;
    }
    if (strcmp(name, "font") == 0) {
        return expand_font(intern, parts, nparts, value, out);
    }
    if (strcmp(name, "flex") == 0) {
        return expand_flex(intern, parts, nparts, value, out);
    }
    if (strcmp(name, "flex-flow") == 0) {
        int i;
        for (i = 0; i < nparts; i++) {
            const char *p = value + parts[i].start;
            size_t pl = parts[i].len;
            if (cb_css__ieqn(p, pl, "row", 3) || cb_css__ieqn(p, pl, "row-reverse", 11) ||
                cb_css__ieqn(p, pl, "column", 6) || cb_css__ieqn(p, pl, "column-reverse", 14))
                lh_emit_slice(out, intern, "flex-direction", value, &parts[i]);
            else
                lh_emit_slice(out, intern, "flex-wrap", value, &parts[i]);
        }
        return 0;
    }
    if (strcmp(name, "gap") == 0) {
        if (nparts >= 1) lh_emit_slice(out, intern, "row-gap", value, &parts[0]);
        if (nparts >= 2) lh_emit_slice(out, intern, "column-gap", value, &parts[1]);
        else if (nparts >= 1)
            lh_emit_slice(out, intern, "column-gap", value, &parts[0]);
        return 0;
    }
    if (strcmp(name, "overflow") == 0) {
        if (nparts >= 1) lh_emit_slice(out, intern, "overflow-x", value, &parts[0]);
        if (nparts >= 2) lh_emit_slice(out, intern, "overflow-y", value, &parts[1]);
        else if (nparts >= 1)
            lh_emit_slice(out, intern, "overflow-y", value, &parts[0]);
        return 0;
    }
    if (strcmp(name, "place-items") == 0) {
        if (nparts >= 1) lh_emit_slice(out, intern, "align-items", value, &parts[0]);
        if (nparts >= 2)
            lh_emit_slice(out, intern, "justify-items", value, &parts[1]);
        else if (nparts >= 1)
            lh_emit_slice(out, intern, "justify-items", value, &parts[0]);
        return 0;
    }
    if (strcmp(name, "place-content") == 0) {
        if (nparts >= 1)
            lh_emit_slice(out, intern, "align-content", value, &parts[0]);
        if (nparts >= 2)
            lh_emit_slice(out, intern, "justify-content", value, &parts[1]);
        else if (nparts >= 1)
            lh_emit_slice(out, intern, "justify-content", value, &parts[0]);
        return 0;
    }
    if (strcmp(name, "text-decoration") == 0) {
        int i;
        int have_line = 0;
        for (i = 0; i < nparts; i++) {
            const char *p = value + parts[i].start;
            size_t pl = parts[i].len;
            if (cb_css__ieqn(p, pl, "underline", 9) || cb_css__ieqn(p, pl, "overline", 8) ||
                cb_css__ieqn(p, pl, "line-through", 12) || cb_css__ieqn(p, pl, "none", 4)) {
                lh_emit_slice(out, intern, "text-decoration-line", value,
                              &parts[i]);
                have_line = 1;
            } else if (cb_css__ieqn(p, pl, "solid", 5) || cb_css__ieqn(p, pl, "double", 6) ||
                       cb_css__ieqn(p, pl, "dotted", 6) || cb_css__ieqn(p, pl, "dashed", 6) ||
                       cb_css__ieqn(p, pl, "wavy", 4)) {
                lh_emit_slice(out, intern, "text-decoration-style", value,
                              &parts[i]);
            } else if (is_color_word(p, pl)) {
                lh_emit_slice(out, intern, "text-decoration-color", value,
                              &parts[i]);
            }
        }
        if (!have_line)
            lh_emit(out, intern, "text-decoration-line", "none", 4);
        return 0;
    }
    if (strcmp(name, "list-style") == 0) {
        int i;
        for (i = 0; i < nparts; i++) {
            const char *p = value + parts[i].start;
            size_t pl = parts[i].len;
            if (cb_css__ieqn(p, pl, "inside", 6) || cb_css__ieqn(p, pl, "outside", 7)) {
                lh_emit_slice(out, intern, "list-style-position", value,
                              &parts[i]);
            } else if (pl > 4 && cb_css__ieqn(p, 4, "url(", 4)) {
                lh_emit_slice(out, intern, "list-style-image", value, &parts[i]);
            } else {
                lh_emit_slice(out, intern, "list-style-type", value, &parts[i]);
            }
        }
        return 0;
    }
    /* Pass-through longhand. */
    lh_emit(out, intern, name, value, len);
    return 0;
}
