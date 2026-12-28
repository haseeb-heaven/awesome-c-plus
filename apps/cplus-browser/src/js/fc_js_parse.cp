/* fc_js_parse.cp — recursive-descent parser for the cplus-browser JS engine.
 *
 * Builds an AST in the eval arena from the token stream produced by
 * fc_js_lex.cp.  Covers ES5 statements/expressions plus the ES6 pieces the
 * engine executes: let/const, arrow functions, template literals, for-of,
 * object shorthand/methods/getters/setters, spread in calls/arrays/objects,
 * default-free destructuring-free function parameters.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_js_internal.hp"

typedef struct fcjs_parser {
    fc_js_tokens *toks;
    uint32_t i;
    fc_js_arena *arena;
    char *err;
    uint32_t err_cap;
    int failed;
    int no_in;
} fcjs_parser;

static fc_js_token *pk(fcjs_parser *p) {
    if (p->i >= p->toks->count)
        return &p->toks->items[p->toks->count - 1u];
    return &p->toks->items[p->i];
}

static fc_js_token *pk_at(fcjs_parser *p, uint32_t off) {
    uint32_t j = p->i + off;
    if (j >= p->toks->count)
        return &p->toks->items[p->toks->count - 1u];
    return &p->toks->items[j];
}

static void perr(fcjs_parser *p, const char *msg) {
    if (!p->failed) {
        p->failed = 1;
        if (p->err != (char *)0 && p->err_cap > 0u)
            snprintf(p->err, (size_t)p->err_cap, "%s (line %d)", msg, pk(p)->line);
    }
}

static int is_p(fcjs_parser *p, const char *s) {
    fc_js_token *t = pk(p);
    return t->kind == TK_PUNC && t->str != (char *)0 && strcmp(t->str, s) == 0;
}

static int is_kw(fcjs_parser *p, const char *s) {
    fc_js_token *t = pk(p);
    return t->kind == TK_IDENT && t->str != (char *)0 && strcmp(t->str, s) == 0;
}

static int is_str_kw(fc_js_token *t, const char *s) {
    return t->kind == TK_IDENT && t->str != (char *)0 && strcmp(t->str, s) == 0;
}

static int is_p_at(fcjs_parser *p, uint32_t off, const char *s) {
    fc_js_token *t = pk_at(p, off);
    return t->kind == TK_PUNC && t->str != (char *)0 && strcmp(t->str, s) == 0;
}

static int eat_p(fcjs_parser *p, const char *s) {
    if (is_p(p, s)) {
        p->i++;
        return 1;
    }
    return 0;
}

static int eat_kw(fcjs_parser *p, const char *s) {
    if (is_kw(p, s)) {
        p->i++;
        return 1;
    }
    return 0;
}

static int expect_p(fcjs_parser *p, const char *s) {
    if (eat_p(p, s))
        return 1;
    {
        char msg[64];
        snprintf(msg, sizeof(msg), "expected '%s'", s);
        perr(p, msg);
    }
    return 0;
}

static fc_js_node *nnew(fcjs_parser *p, int kind) {
    fc_js_node *n = (fc_js_node *)fcjs_arena_alloc(p->arena, (uint32_t)sizeof(fc_js_node));
    if (n == (fc_js_node *)0) {
        perr(p, "out of memory");
        return (fc_js_node *)0;
    }
    memset(n, 0, sizeof(*n));
    n->kind = kind;
    n->line = pk(p)->line;
    return n;
}

static void nlist_add(fcjs_parser *p, fc_js_nodelist *l, fc_js_node *n) {
    if (l->count >= l->cap) {
        uint32_t ncap = l->cap == 0u ? 8u : l->cap * 2u;
        fc_js_node **ni = (fc_js_node **)fcjs_arena_alloc(p->arena, ncap * (uint32_t)sizeof(fc_js_node *));
        if (ni == (fc_js_node **)0) {
            perr(p, "out of memory");
            return;
        }
        if (l->items != (fc_js_node **)0 && l->count > 0u)
            memcpy(ni, l->items, (size_t)l->count * sizeof(fc_js_node *));
        l->items = ni;
        l->cap = ncap;
    }
    l->items[l->count++] = n;
}

static char *arena_dup(fcjs_parser *p, const char *s, uint32_t len) {
    return fcjs_arena_strndup(p->arena, s, len);
}

static int is_ident_tok(fc_js_token *t) {
    return t->kind == TK_IDENT;
}

static int kw_is_reserved(fc_js_token *t) {
    static const char *kw[] = { "var", "let", "const", "function", "return", "if", "else",
        "for", "while", "do", "break", "continue", "true", "false", "null", "new",
        "this", "typeof", "instanceof", "in", "try", "catch", "finally", "throw",
        "switch", "case", "default", "void", "delete", "class", "extends", "super",
        "import", "export", "async", "await", "yield", "with", (const char *)0 };
    int i;
    if (t->kind != TK_IDENT || t->str == (char *)0)
        return 0;
    for (i = 0; kw[i] != (const char *)0; i++) {
        if (strcmp(t->str, kw[i]) == 0)
            return 1;
    }
    return 0;
}

static fc_js_node *parse_expression(fcjs_parser *p);
static fc_js_node *parse_assignment(fcjs_parser *p);
static fc_js_node *parse_statement(fcjs_parser *p);
static fc_js_node *parse_block(fcjs_parser *p);
static fc_js_node *parse_function_node(fcjs_parser *p, int is_arrow);
static fc_js_node *parse_primary_chain(fcjs_parser *p);
static fc_js_node *parse_pattern(fcjs_parser *p);
static fc_js_node *parse_class_node(fcjs_parser *p, int is_decl);
static fc_js_node *parse_unary(fcjs_parser *p);

static void semicolon(fcjs_parser *p) {
    if (eat_p(p, ";"))
        return;
    if (is_p(p, "}") || pk(p)->kind == TK_EOF || pk(p)->nl_before)
        return;
    perr(p, "expected ';'");
}

/* consume a property-name / identifier token, accepting reserved words */
static char * CPLUS_NULLABLE parse_name(fcjs_parser *p, uint32_t *out_len) {
    fc_js_token *t = pk(p);
    if (t->kind != TK_IDENT) {
        perr(p, "expected identifier");
        return (char *)0;
    }
    p->i++;
    if (out_len != (uint32_t *)0)
        *out_len = t->len;
    return arena_dup(p, t->str, t->len);
}

static int is_assign_op(fcjs_parser *p, int *op) {
    *op = OP_NONE;
    if (is_p(p, "=")) return 1;
    if (is_p(p, "+=")) { *op = OP_ADD; return 1; }
    if (is_p(p, "-=")) { *op = OP_SUB; return 1; }
    if (is_p(p, "*=")) { *op = OP_MUL; return 1; }
    if (is_p(p, "/=")) { *op = OP_DIV; return 1; }
    if (is_p(p, "%=")) { *op = OP_MOD; return 1; }
    if (is_p(p, "**=")) { *op = OP_POW; return 1; }
    if (is_p(p, "<<=")) { *op = OP_SHL; return 1; }
    if (is_p(p, ">>=")) { *op = OP_SHR; return 1; }
    if (is_p(p, ">>>=")) { *op = OP_USHR; return 1; }
    if (is_p(p, "&=")) { *op = OP_BIT_AND; return 1; }
    if (is_p(p, "|=")) { *op = OP_BIT_OR; return 1; }
    if (is_p(p, "^=")) { *op = OP_BIT_XOR; return 1; }
    return 0;
}

static int binary_op_of(fcjs_parser *p) {
    if (pk(p)->kind == TK_PUNC) {
        const char *s = pk(p)->str;
        if (strcmp(s, "||") == 0) return OP_OROR;
        if (strcmp(s, "&&") == 0) return OP_ANDAND;
        if (strcmp(s, "??") == 0) return OP_NULLISH;
        if (strcmp(s, "|") == 0) return OP_BIT_OR;
        if (strcmp(s, "^") == 0) return OP_BIT_XOR;
        if (strcmp(s, "&") == 0) return OP_BIT_AND;
        if (strcmp(s, "==") == 0) return OP_EQ;
        if (strcmp(s, "!=") == 0) return OP_NE;
        if (strcmp(s, "===") == 0) return OP_SEQ;
        if (strcmp(s, "!==") == 0) return OP_SNE;
        if (strcmp(s, "<") == 0) return OP_LT;
        if (strcmp(s, ">") == 0) return OP_GT;
        if (strcmp(s, "<=") == 0) return OP_LE;
        if (strcmp(s, ">=") == 0) return OP_GE;
        if (strcmp(s, "<<") == 0) return OP_SHL;
        if (strcmp(s, ">>") == 0) return OP_SHR;
        if (strcmp(s, ">>>") == 0) return OP_USHR;
        if (strcmp(s, "+") == 0) return OP_ADD;
        if (strcmp(s, "-") == 0) return OP_SUB;
        if (strcmp(s, "*") == 0) return OP_MUL;
        if (strcmp(s, "/") == 0) return OP_DIV;
        if (strcmp(s, "%") == 0) return OP_MOD;
        if (strcmp(s, "**") == 0) return OP_POW;
        return 0;
    }
    if (pk(p)->kind == TK_IDENT) {
        const char *s = pk(p)->str;
        if (strcmp(s, "in") == 0 && !p->no_in) return OP_IN;
        if (strcmp(s, "instanceof") == 0) return OP_INSTANCEOF;
    }
    return 0;
}

static int bin_prec(int op) {
    switch (op) {
    case OP_NULLISH: return 1;
    case OP_OROR: return 2;
    case OP_ANDAND: return 3;
    case OP_BIT_OR: return 4;
    case OP_BIT_XOR: return 5;
    case OP_BIT_AND: return 6;
    case OP_EQ: case OP_NE: case OP_SEQ: case OP_SNE: return 7;
    case OP_LT: case OP_GT: case OP_LE: case OP_GE: case OP_IN: case OP_INSTANCEOF: return 8;
    case OP_SHL: case OP_SHR: case OP_USHR: return 9;
    case OP_ADD: case OP_SUB: return 10;
    case OP_MUL: case OP_DIV: case OP_MOD: return 11;
    case OP_POW: return 12;
    default: return 0;
    }
}

static fc_js_node *mk_ident_node(fcjs_parser *p, const char *s, uint32_t len) {
    fc_js_node *n = nnew(p, ND_IDENT);
    if (n == (fc_js_node *)0) return (fc_js_node *)0;
    n->str = arena_dup(p, s, len);
    n->slen = len;
    return n;
}

static void fn_push_param(fcjs_parser *p, fc_js_node *fn, char *name,
                          fc_js_node *pattern, fc_js_node *def) {
    if (fn->param_count >= fn->param_cap) {
        uint32_t ncap = fn->param_cap == 0u ? 4u : fn->param_cap * 2u;
        char **np = (char **)fcjs_arena_alloc(p->arena, ncap * (uint32_t)sizeof(char *));
        fc_js_node **nd = (fc_js_node **)0;
        fc_js_node **nt = (fc_js_node **)0;
        if (np == (char **)0) { perr(p, "out of memory"); return; }
        if (fn->params != (char **)0)
            memcpy(np, fn->params, (size_t)fn->param_count * sizeof(char *));
        nd = (fc_js_node **)fcjs_arena_alloc(p->arena, ncap * (uint32_t)sizeof(fc_js_node *));
        if (nd == (fc_js_node **)0) { perr(p, "out of memory"); return; }
        if (fn->param_defaults != (fc_js_node **)0)
            memcpy(nd, fn->param_defaults, (size_t)fn->param_count * sizeof(fc_js_node *));
        nt = (fc_js_node **)fcjs_arena_alloc(p->arena, ncap * (uint32_t)sizeof(fc_js_node *));
        if (nt == (fc_js_node **)0) { perr(p, "out of memory"); return; }
        if (fn->param_patterns != (fc_js_node **)0)
            memcpy(nt, fn->param_patterns, (size_t)fn->param_count * sizeof(fc_js_node *));
        fn->params = np;
        fn->param_defaults = nd;
        fn->param_patterns = nt;
        fn->param_cap = ncap;
    }
    fn->params[fn->param_count] = name;
    fn->param_defaults[fn->param_count] = def;
    fn->param_patterns[fn->param_count] = pattern;
    fn->param_count++;
}

static void parse_params(fcjs_parser *p, fc_js_node *fn) {
    if (!expect_p(p, "("))
        return;
    while (!p->failed && !is_p(p, ")")) {
        uint32_t len = 0;
        if (eat_p(p, "...")) {
            char *inner = parse_name(p, &len);
            char *rest;
            if (inner == (char *)0) return;
            rest = (char *)fcjs_arena_alloc(p->arena, len + 4u);
            if (rest == (char *)0) { perr(p, "out of memory"); return; }
            rest[0] = '.'; rest[1] = '.'; rest[2] = '.'; rest[3] = '\0';
            memcpy(rest + 3, inner, len + 1u);
            fn_push_param(p, fn, rest, (fc_js_node *)0, (fc_js_node *)0);
            break;
        }
        {
            fc_js_node *pattern = (fc_js_node *)0;
            fc_js_node *def = (fc_js_node *)0;
            char * CPLUS_NULLABLE name = (char *)0;
            if (is_p(p, "[") || is_p(p, "{")) {
                pattern = parse_pattern(p);
            } else {
                name = parse_name(p, &len);
                if (name == (char *)0) return;
            }
            if (is_p(p, "=")) {
                p->i++;
                def = parse_assignment(p);
            }
            fn_push_param(p, fn, name, pattern, def);
        }
        if (!eat_p(p, ","))
            break;
    }
    expect_p(p, ")");
}

static fc_js_node *parse_pattern(fcjs_parser *p) {
    fc_js_node *target;
    if (is_p(p, "[")) {
        p->i++;
        target = nnew(p, ND_ARRAY);
        if (target == (fc_js_node *)0) return (fc_js_node *)0;
        while (!p->failed && !is_p(p, "]")) {
            fc_js_node *el;
            if (is_p(p, ",")) {
                p->i++;
                nlist_add(p, &target->list, nnew(p, ND_UNDEFINED));
                continue;
            }
            if (eat_p(p, "...")) {
                el = nnew(p, ND_SPREAD);
                if (el != (fc_js_node *)0) el->a = parse_pattern(p);
            } else {
                el = parse_pattern(p);
            }
            nlist_add(p, &target->list, el);
            if (!eat_p(p, ","))
                break;
        }
        expect_p(p, "]");
    } else if (is_p(p, "{")) {
        p->i++;
        target = nnew(p, ND_OBJECT);
        if (target == (fc_js_node *)0) return (fc_js_node *)0;
        while (!p->failed && !is_p(p, "}")) {
            fc_js_node *prop = nnew(p, ND_PROP);
            if (prop == (fc_js_node *)0) return (fc_js_node *)0;
            if (eat_p(p, "...")) {
                prop->flags = 8;
                prop->b = parse_pattern(p);
                nlist_add(p, &target->list, prop);
                if (!eat_p(p, ","))
                    break;
                continue;
            }
            if (is_p(p, "[")) {
                p->i++;
                prop->a = parse_assignment(p);
                expect_p(p, "]");
                prop->flags = 1;
                if (eat_p(p, ":")) {
                    prop->b = parse_pattern(p);
                } else {
                    prop->b = (fc_js_node *)0;
                }
            } else {
                uint32_t klen = 0;
                char * CPLUS_NULLABLE key = (char *)0;
                if (pk(p)->kind == TK_STR) {
                    key = arena_dup(p, pk(p)->str, pk(p)->len);
                    klen = pk(p)->len;
                    p->i++;
                } else if (pk(p)->kind == TK_NUM) {
                    char nbuf[32];
                    snprintf(nbuf, sizeof(nbuf), "%.15g", pk(p)->num);
                    key = arena_dup(p, nbuf, (uint32_t)strlen(nbuf));
                    klen = (uint32_t)strlen(nbuf);
                    p->i++;
                } else {
                    key = parse_name(p, &klen);
                }
                if (key == (char *)0) return target;
                prop->str = key;
                prop->slen = klen;
                if (eat_p(p, ":")) {
                    prop->b = parse_pattern(p);
                } else {
                    fc_js_node *id = mk_ident_node(p, key, klen);
                    if (is_p(p, "=")) {
                        fc_js_node *asg;
                        p->i++;
                        asg = nnew(p, ND_ASSIGN);
                        if (asg != (fc_js_node *)0) {
                            asg->a = id;
                            asg->b = parse_assignment(p);
                        }
                        prop->b = asg;
                        prop->flags |= 16;
                    } else {
                        prop->b = id;
                        prop->flags |= 16;
                    }
                    if (is_p(p, "=")) {
                        fc_js_node *asg;
                        p->i++;
                        asg = nnew(p, ND_ASSIGN);
                        if (asg != (fc_js_node *)0) {
                            asg->a = prop->b;
                            asg->b = parse_assignment(p);
                        }
                        prop->b = asg;
                    }
                }
            }
            if (prop->b != (fc_js_node *)0 && is_p(p, "=") && prop->b->kind != ND_ASSIGN) {
                fc_js_node *asg;
                p->i++;
                asg = nnew(p, ND_ASSIGN);
                if (asg != (fc_js_node *)0) {
                    asg->a = prop->b;
                    asg->b = parse_assignment(p);
                }
                prop->b = asg;
            }
            nlist_add(p, &target->list, prop);
            if (!eat_p(p, ","))
                break;
        }
        expect_p(p, "}");
    } else {
        uint32_t len = 0;
        char *name = parse_name(p, &len);
        if (name == (char *)0) return (fc_js_node *)0;
        target = mk_ident_node(p, name, len);
    }
    if (is_p(p, "=")) {
        fc_js_node *asg = nnew(p, ND_ASSIGN);
        p->i++;
        if (asg != (fc_js_node *)0) {
            asg->a = target;
            asg->b = parse_assignment(p);
            return asg;
        }
    }
    return target;
}

static fc_js_node *parse_function_node(fcjs_parser *p, int is_arrow) {
    fc_js_node *fn = nnew(p, ND_FUNC);
    if (fn == (fc_js_node *)0) return (fc_js_node *)0;
    fn->flags = is_arrow ? 1 : 0;
    if (is_arrow) {
        if (is_p(p, "(")) {
            parse_params(p, fn);
        } else {
            uint32_t len = 0;
            char *name = parse_name(p, &len);
            char **np = (char **)fcjs_arena_alloc(p->arena, (uint32_t)sizeof(char *));
            if (name != (char *)0 && np != (char **)0) {
                np[0] = name;
                fn->params = np;
                fn->param_count = 1u;
            }
        }
        expect_p(p, "=>");
        if (is_p(p, "{")) {
            fc_js_node *blk = parse_block(p);
            if (blk != (fc_js_node *)0)
                fn->list = blk->list;
        } else {
            fn->flags |= 2;
            fn->a = parse_assignment(p);
        }
        return fn;
    }
    /* classic function: optional name, params, block */
    if (pk(p)->kind == TK_IDENT && !is_p(p, "(")) {
        uint32_t len = 0;
        char *name = parse_name(p, &len);
        fn->name = name;
    }
    parse_params(p, fn);
    {
        fc_js_node *blk = parse_block(p);
        if (blk != (fc_js_node *)0)
            fn->list = blk->list;
    }
    return fn;
}

static fc_js_node *parse_class_node(fcjs_parser *p, int is_decl) {
    fc_js_node *c = nnew(p, is_decl ? ND_CLASS : ND_CLASS);
    if (c == (fc_js_node *)0) return (fc_js_node *)0;
    if (is_decl) c->flags |= 1;
    if (pk(p)->kind == TK_IDENT && !is_kw(p, "extends") && !is_p(p, "{")) {
        uint32_t len = 0;
        c->name = parse_name(p, &len);
    }
    if (eat_kw(p, "extends")) {
        c->a = parse_unary(p);
    }
    if (!expect_p(p, "{"))
        return c;
    while (!p->failed && !is_p(p, "}") && pk(p)->kind != TK_EOF) {
        int is_static = 0;
        int is_get = 0;
        int is_set = 0;
        int is_async = 0;
        fc_js_node *prop = nnew(p, ND_PROP);
        if (prop == (fc_js_node *)0) return c;
        if (eat_p(p, ";"))
            continue;
        if (is_kw(p, "static") && !is_p_at(p, 1, "(")) {
            p->i++;
            is_static = 1;
        }
        if (is_kw(p, "async") && !is_p_at(p, 1, "(")) {
            p->i++;
            is_async = 1;
        }
        if ((is_kw(p, "get") || is_kw(p, "set")) &&
            (pk_at(p, 1)->kind == TK_IDENT || is_p_at(p, 1, "[") ||
             pk_at(p, 1)->kind == TK_STR || pk_at(p, 1)->kind == TK_NUM)) {
            is_get = is_kw(p, "get");
            is_set = !is_get;
            p->i++;
        }
        if (is_p(p, "[")) {
            p->i++;
            prop->a = parse_assignment(p);
            expect_p(p, "]");
            prop->flags |= 1;
        } else if (pk(p)->kind == TK_STR) {
            prop->str = arena_dup(p, pk(p)->str, pk(p)->len);
            prop->slen = pk(p)->len;
            p->i++;
        } else if (pk(p)->kind == TK_NUM) {
            char nbuf[32];
            snprintf(nbuf, sizeof(nbuf), "%.15g", pk(p)->num);
            prop->str = arena_dup(p, nbuf, (uint32_t)strlen(nbuf));
            prop->slen = (uint32_t)strlen(nbuf);
            p->i++;
        } else if (pk(p)->kind == TK_IDENT) {
            prop->str = arena_dup(p, pk(p)->str, pk(p)->len);
            prop->slen = pk(p)->len;
            p->i++;
        } else {
            perr(p, "expected class member name");
            return c;
        }
        if (is_static) prop->flags |= 64;
        if (is_get) prop->flags |= 2;
        if (is_set) prop->flags |= 4;
        if (is_p(p, "(")) {
            prop->b = parse_function_node(p, 0);
            prop->flags |= 32;
            if (is_async && prop->b != (fc_js_node *)0)
                prop->b->flags |= 8;
        } else if (eat_p(p, "=")) {
            prop->b = parse_assignment(p);
            prop->flags |= 128;
            semicolon(p);
        } else {
            prop->b = nnew(p, ND_UNDEFINED);
            prop->flags |= 128;
            semicolon(p);
        }
        nlist_add(p, &c->list, prop);
    }
    expect_p(p, "}");
    return c;
}

static fc_js_node *parse_primary(fcjs_parser *p) {
    fc_js_token *t = pk(p);
    fc_js_node *n;
    if (t->kind == TK_NUM) {
        n = nnew(p, ND_NUM);
        if (n != (fc_js_node *)0) n->num = t->num;
        p->i++;
        return n;
    }
    if (t->kind == TK_STR) {
        n = nnew(p, ND_STR);
        if (n != (fc_js_node *)0) {
            n->str = arena_dup(p, t->str, t->len);
            n->slen = t->len;
        }
        p->i++;
        return n;
    }
    if (t->kind == TK_REGEX) {
        n = nnew(p, ND_REGEX);
        if (n != (fc_js_node *)0) {
            n->str = arena_dup(p, t->str, t->len);
            n->slen = t->len;
            n->op = t->tflag;
        }
        p->i++;
        return n;
    }
    if (t->kind == TK_TSTR) {
        if (t->tflag == 0) {
            n = nnew(p, ND_STR);
            if (n != (fc_js_node *)0) {
                n->str = arena_dup(p, t->str, t->len);
                n->slen = t->len;
            }
            p->i++;
            return n;
        }
        {
            uint32_t cap = 4u;
            uint32_t count = 0u;
            fc_js_tplpart *parts = (fc_js_tplpart *)fcjs_arena_alloc(p->arena,
                                    cap * (uint32_t)sizeof(fc_js_tplpart));
            uint32_t j;
            if (parts == (fc_js_tplpart *)0) { perr(p, "out of memory"); return (fc_js_node *)0; }
            memset(parts, 0, cap * sizeof(fc_js_tplpart));
            for (;;) {
                fc_js_token *ct;
                if (count >= cap) {
                    uint32_t ncap = cap * 2u;
                    fc_js_tplpart *np = (fc_js_tplpart *)fcjs_arena_alloc(p->arena,
                                          ncap * (uint32_t)sizeof(fc_js_tplpart));
                    if (np == (fc_js_tplpart *)0) { perr(p, "out of memory"); return (fc_js_node *)0; }
                    memset(np, 0, ncap * sizeof(fc_js_tplpart));
                    memcpy(np, parts, (size_t)count * sizeof(fc_js_tplpart));
                    parts = np;
                    cap = ncap;
                }
                parts[count].text = arena_dup(p, t->str, t->len);
                parts[count].len = t->len;
                parts[count].expr = (fc_js_node *)0;
                count++;
                if (t->tflag == 2)
                    break;
                p->i++;
                {
                    fc_js_node *expr = parse_expression(p);
                    if (p->failed) return (fc_js_node *)0;
                    if (count >= cap) {
                        uint32_t ncap = cap * 2u;
                        fc_js_tplpart *np = (fc_js_tplpart *)fcjs_arena_alloc(p->arena,
                                              ncap * (uint32_t)sizeof(fc_js_tplpart));
                        if (np == (fc_js_tplpart *)0) { perr(p, "out of memory"); return (fc_js_node *)0; }
                        memset(np, 0, ncap * sizeof(fc_js_tplpart));
                        memcpy(np, parts, (size_t)count * sizeof(fc_js_tplpart));
                        parts = np;
                        cap = ncap;
                    }
                    parts[count].text = (char *)0;
                    parts[count].len = 0u;
                    parts[count].expr = expr;
                    count++;
                }
                ct = pk(p);
                if (ct->kind != TK_TSTR) {
                    perr(p, "malformed template literal");
                    return (fc_js_node *)0;
                }
                t = ct;
            }
            p->i++;
            n = nnew(p, ND_TEMPLATE);
            if (n != (fc_js_node *)0) {
                n->tparts = parts;
                n->tpart_count = count;
            }
            (void)j;
            return n;
        }
    }
    if (t->kind == TK_IDENT) {
        if (strcmp(t->str, "true") == 0 || strcmp(t->str, "false") == 0) {
            n = nnew(p, ND_BOOL);
            if (n != (fc_js_node *)0) n->flags = strcmp(t->str, "true") == 0 ? 1 : 0;
            p->i++;
            return n;
        }
        if (strcmp(t->str, "null") == 0) { p->i++; return nnew(p, ND_NULL); }
        if (strcmp(t->str, "undefined") == 0) { p->i++; return nnew(p, ND_UNDEFINED); }
        if (strcmp(t->str, "this") == 0) { p->i++; return nnew(p, ND_THIS); }
        if (strcmp(t->str, "function") == 0) {
            p->i++;
            return parse_function_node(p, 0);
        }
        if (strcmp(t->str, "class") == 0) {
            p->i++;
            return parse_class_node(p, 0);
        }
        if (strcmp(t->str, "super") == 0) {
            p->i++;
            return nnew(p, ND_SUPER);
        }
        if (strcmp(t->str, "await") == 0) {
            p->i++;
            n = nnew(p, ND_AWAIT);
            if (n != (fc_js_node *)0) n->a = parse_unary(p);
            return n;
        }
        if (strcmp(t->str, "async") == 0 && pk_at(p, 1)->kind == TK_IDENT &&
            strcmp(pk_at(p, 1)->str, "function") == 0) {
            p->i += 2u;
            n = parse_function_node(p, 0);
            if (n != (fc_js_node *)0) n->flags |= 8;
            return n;
        }
        if (strcmp(t->str, "new") == 0) {
            p->i++;
            n = nnew(p, ND_NEW);
            if (n == (fc_js_node *)0) return (fc_js_node *)0;
            n->a = parse_primary_chain(p);
            if (n->a != (fc_js_node *)0 && is_p(p, "(")) {
                p->i++;
                while (!p->failed && !is_p(p, ")")) {
                    fc_js_node *arg;
                    if (eat_p(p, "...")) {
                        arg = nnew(p, ND_SPREAD);
                        if (arg != (fc_js_node *)0) arg->a = parse_assignment(p);
                    } else {
                        arg = parse_assignment(p);
                    }
                    nlist_add(p, &n->list, arg);
                    if (!eat_p(p, ","))
                        break;
                }
                expect_p(p, ")");
            }
            return n;
        }
        {
            n = mk_ident_node(p, t->str, t->len);
            p->i++;
            return n;
        }
    }
    if (is_p(p, "(")) {
        p->i++;
        n = parse_expression(p);
        expect_p(p, ")");
        return n;
    }
    if (is_p(p, "[")) {
        p->i++;
        n = nnew(p, ND_ARRAY);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        while (!p->failed && !is_p(p, "]")) {
            fc_js_node *el;
            if (is_p(p, ",")) {
                p->i++;
                nlist_add(p, &n->list, nnew(p, ND_UNDEFINED));
                continue;
            }
            if (eat_p(p, "...")) {
                el = nnew(p, ND_SPREAD);
                if (el != (fc_js_node *)0) el->a = parse_assignment(p);
            } else {
                el = parse_assignment(p);
            }
            nlist_add(p, &n->list, el);
            if (!eat_p(p, ","))
                break;
        }
        expect_p(p, "]");
        return n;
    }
    if (is_p(p, "{")) {
        p->i++;
        n = nnew(p, ND_OBJECT);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        while (!p->failed && !is_p(p, "}")) {
            fc_js_node *prop = nnew(p, ND_PROP);
            if (prop == (fc_js_node *)0) return (fc_js_node *)0;
            if (eat_p(p, "...")) {
                prop->flags = 8;
                prop->b = parse_assignment(p);
                nlist_add(p, &n->list, prop);
                if (!eat_p(p, ","))
                    break;
                continue;
            }
            if ((is_kw(p, "get") || is_kw(p, "set")) &&
                (pk_at(p, 1)->kind == TK_IDENT || is_p_at(p, 1, "["))) {
                int is_get = is_kw(p, "get");
                uint32_t save_i;
                p->i++;
                save_i = p->i;
                if (is_p(p, "[")) {
                    p->i++;
                    prop->a = parse_assignment(p);
                    expect_p(p, "]");
                    prop->flags = 1;
                } else {
                    uint32_t len = 0;
                    char *name = parse_name(p, &len);
                    prop->str = name;
                    prop->slen = len;
                }
                if (is_p(p, "(")) {
                    prop->b = parse_function_node(p, 0);
                    if (is_get) prop->flags |= 2; else prop->flags |= 4;
                    nlist_add(p, &n->list, prop);
                    if (!eat_p(p, ","))
                        break;
                    continue;
                }
                /* not an accessor after all: rewind and parse as a normal key */
                p->i = save_i - 1u;
                prop->a = (fc_js_node *)0;
                prop->flags = 0;
            }
            if (is_p(p, "[")) {
                p->i++;
                prop->a = parse_assignment(p);
                expect_p(p, "]");
                prop->flags = 1;
            } else if (pk(p)->kind == TK_STR) {
                prop->str = arena_dup(p, pk(p)->str, pk(p)->len);
                prop->slen = pk(p)->len;
                p->i++;
            } else if (pk(p)->kind == TK_NUM) {
                char nbuf[32];
                snprintf(nbuf, sizeof(nbuf), "%.15g", pk(p)->num);
                prop->str = arena_dup(p, nbuf, (uint32_t)strlen(nbuf));
                prop->slen = (uint32_t)strlen(nbuf);
                p->i++;
            } else if (pk(p)->kind == TK_IDENT) {
                prop->str = arena_dup(p, pk(p)->str, pk(p)->len);
                prop->slen = pk(p)->len;
                p->i++;
            } else {
                perr(p, "expected property name");
                return (fc_js_node *)0;
            }
            if (is_p(p, "(")) {
                prop->b = parse_function_node(p, 0);
                prop->flags |= 32;
            } else if (eat_p(p, ":")) {
                prop->b = parse_assignment(p);
            } else {
                /* shorthand {x} */
                prop->b = mk_ident_node(p, prop->str, prop->slen);
                prop->flags |= 16;
            }
            nlist_add(p, &n->list, prop);
            if (!eat_p(p, ","))
                break;
        }
        expect_p(p, "}");
        return n;
    }
    perr(p, "unexpected token in expression");
    return (fc_js_node *)0;
}

/* primary + member accesses/calls (no postfix ++); used as `new`'s callee */
static fc_js_node *parse_primary_chain(fcjs_parser *p) {
    fc_js_node *n = parse_primary(p);
    if (p->failed) return n;
    for (;;) {
        if (is_p(p, ".")) {
            fc_js_node *m;
            uint32_t len = 0;
            char *name;
            p->i++;
            name = parse_name(p, &len);
            if (name == (char *)0) return n;
            m = nnew(p, ND_MEMBER);
            if (m == (fc_js_node *)0) return n;
            m->a = n;
            m->str = name;
            m->slen = len;
            n = m;
            continue;
        }
        if (is_p(p, "[")) {
            fc_js_node *m;
            p->i++;
            m = nnew(p, ND_MEMBER);
            if (m == (fc_js_node *)0) return n;
            m->a = n;
            m->b = parse_expression(p);
            m->flags = 1;
            expect_p(p, "]");
            n = m;
            continue;
        }
        break;
    }
    return n;
}

static fc_js_node *parse_postfix_from(fcjs_parser *p, fc_js_node *n) {
    for (;;) {
        if (p->failed) return n;
        if (is_p(p, ".")) {
            fc_js_node *m;
            uint32_t len = 0;
            char *name;
            p->i++;
            name = parse_name(p, &len);
            if (name == (char *)0) return n;
            m = nnew(p, ND_MEMBER);
            if (m == (fc_js_node *)0) return n;
            m->a = n;
            m->str = name;
            m->slen = len;
            n = m;
            continue;
        }
        if (is_p(p, "[")) {
            fc_js_node *m;
            p->i++;
            m = nnew(p, ND_MEMBER);
            if (m == (fc_js_node *)0) return n;
            m->a = n;
            m->b = parse_expression(p);
            m->flags = 1;
            expect_p(p, "]");
            n = m;
            continue;
        }
        if (is_p(p, "(")) {
            fc_js_node *c = nnew(p, ND_CALL);
            if (c == (fc_js_node *)0) return n;
            p->i++;
            c->a = n;
            while (!p->failed && !is_p(p, ")")) {
                fc_js_node *arg;
                if (eat_p(p, "...")) {
                    arg = nnew(p, ND_SPREAD);
                    if (arg != (fc_js_node *)0) arg->a = parse_assignment(p);
                } else {
                    arg = parse_assignment(p);
                }
                nlist_add(p, &c->list, arg);
                if (!eat_p(p, ","))
                    break;
            }
            expect_p(p, ")");
            n = c;
            continue;
        }
        if ((is_p(p, "++") || is_p(p, "--")) && !pk(p)->nl_before) {
            fc_js_node *u = nnew(p, ND_UPDATE);
            if (u == (fc_js_node *)0) return n;
            u->op = is_p(p, "++") ? OP_INC : OP_DEC;
            u->flags = 0;
            u->a = n;
            p->i++;
            n = u;
            continue;
        }
        break;
    }
    return n;
}

static fc_js_node *parse_unary(fcjs_parser *p) {
    if (is_p(p, "!") || is_p(p, "~") || is_p(p, "+") || is_p(p, "-")) {
        fc_js_node *n = nnew(p, ND_UNARY);
        const char *s = pk(p)->str;
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        if (strcmp(s, "!") == 0) n->op = OP_NOT;
        else if (strcmp(s, "~") == 0) n->op = OP_BIT_NOT;
        else if (strcmp(s, "+") == 0) n->op = OP_POS;
        else n->op = OP_NEG;
        p->i++;
        n->a = parse_unary(p);
        return n;
    }
    if (is_kw(p, "typeof")) {
        fc_js_node *n = nnew(p, ND_UNARY);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        n->op = OP_TYPEOF;
        p->i++;
        n->a = parse_unary(p);
        return n;
    }
    if (is_kw(p, "void")) {
        fc_js_node *n = nnew(p, ND_UNARY);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        n->op = OP_VOID;
        p->i++;
        n->a = parse_unary(p);
        return n;
    }
    if (is_kw(p, "await")) {
        fc_js_node *n = nnew(p, ND_AWAIT);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        p->i++;
        n->a = parse_unary(p);
        return n;
    }
    if (is_kw(p, "delete")) {
        fc_js_node *n = nnew(p, ND_UNARY);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        n->op = OP_DELETE;
        p->i++;
        n->a = parse_unary(p);
        return n;
    }
    if (is_p(p, "++") || is_p(p, "--")) {
        fc_js_node *n = nnew(p, ND_UPDATE);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        n->op = is_p(p, "++") ? OP_INC : OP_DEC;
        n->flags = 1;
        p->i++;
        n->a = parse_unary(p);
        return n;
    }
    {
        fc_js_node *n = parse_primary(p);
        if (p->failed) return n;
        return parse_postfix_from(p, n);
    }
}

static fc_js_node *parse_binary(fcjs_parser *p, int min_prec) {
    fc_js_node *left = parse_unary(p);
    while (!p->failed) {
        int op = binary_op_of(p);
        int prec;
        int next_min;
        fc_js_node *right;
        fc_js_node *bin;
        if (op == 0)
            break;
        prec = bin_prec(op);
        if (prec < min_prec)
            break;
        p->i++;
        next_min = (op == OP_POW) ? prec : prec + 1;
        right = parse_binary(p, next_min);
        bin = nnew(p, (op == OP_ANDAND || op == OP_OROR || op == OP_NULLISH) ? ND_LOGICAL : ND_BINARY);
        if (bin == (fc_js_node *)0) return left;
        bin->op = op;
        bin->a = left;
        bin->b = right;
        left = bin;
    }
    return left;
}

static fc_js_node *parse_conditional(fcjs_parser *p) {
    fc_js_node *test = parse_binary(p, 1);
    if (!p->failed && is_p(p, "?")) {
        fc_js_node *c = nnew(p, ND_COND);
        if (c == (fc_js_node *)0) return test;
        p->i++;
        c->a = test;
        c->b = parse_assignment(p);
        expect_p(p, ":");
        c->c = parse_assignment(p);
        return c;
    }
    return test;
}

static int arrow_ahead(fcjs_parser *p) {
    fc_js_token *t = pk(p);
    if (is_ident_tok(t) && !kw_is_reserved(t) && is_p_at(p, 1, "=>"))
        return 1;
    if (is_p(p, "(")) {
        uint32_t j = p->i;
        int depth = 0;
        while (j < p->toks->count) {
            fc_js_token *u = &p->toks->items[j];
            if (u->kind == TK_EOF)
                return 0;
            if (u->kind == TK_PUNC) {
                if (strcmp(u->str, "(") == 0) depth++;
                else if (strcmp(u->str, ")") == 0) {
                    depth--;
                    if (depth == 0) {
                        if (j + 1u < p->toks->count) {
                            fc_js_token *v = &p->toks->items[j + 1u];
                            return v->kind == TK_PUNC && strcmp(v->str, "=>") == 0;
                        }
                        return 0;
                    }
                }
            }
            j++;
        }
    }
    return 0;
}

static int arrow_ahead_at(fcjs_parser *p, uint32_t off) {
    fc_js_token *t = pk_at(p, off);
    if (t->kind == TK_IDENT && !kw_is_reserved(t) && is_p_at(p, off + 1u, "=>"))
        return 1;
    if (is_p_at(p, off, "(")) {
        uint32_t j = p->i + off;
        int depth = 0;
        while (j < p->toks->count) {
            fc_js_token *u = &p->toks->items[j];
            if (u->kind == TK_EOF)
                return 0;
            if (u->kind == TK_PUNC) {
                if (strcmp(u->str, "(") == 0) depth++;
                else if (strcmp(u->str, ")") == 0) {
                    depth--;
                    if (depth == 0) {
                        if (j + 1u < p->toks->count) {
                            fc_js_token *v = &p->toks->items[j + 1u];
                            return v->kind == TK_PUNC && strcmp(v->str, "=>") == 0;
                        }
                        return 0;
                    }
                }
            }
            j++;
        }
    }
    return 0;
}

static fc_js_node *parse_assignment(fcjs_parser *p) {
    fc_js_node *left;
    int op = OP_NONE;
    if (is_kw(p, "async") && arrow_ahead_at(p, 1u)) {
        fc_js_node *fn;
        p->i++;
        fn = parse_function_node(p, 1);
        if (fn != (fc_js_node *)0) fn->flags |= 8;
        return fn;
    }
    if (arrow_ahead(p)) {
        fc_js_node *fn = parse_function_node(p, 1);
        return fn;
    }
    left = parse_conditional(p);
    if (p->failed)
        return left;
    if (is_assign_op(p, &op)) {
        fc_js_node *n = nnew(p, ND_ASSIGN);
        if (n == (fc_js_node *)0) return left;
        p->i++;
        n->op = op;
        n->a = left;
        n->b = parse_assignment(p);
        return n;
    }
    return left;
}

static fc_js_node *parse_expression(fcjs_parser *p) {
    fc_js_node *n = parse_assignment(p);
    if (!p->failed && is_p(p, ",")) {
        fc_js_node *seq = nnew(p, ND_SEQ);
        if (seq == (fc_js_node *)0) return n;
        nlist_add(p, &seq->list, n);
        while (eat_p(p, ","))
            nlist_add(p, &seq->list, parse_assignment(p));
        return seq;
    }
    return n;
}

static fc_js_node *parse_var_decl(fcjs_parser *p, int kind) {
    /* kind: 0 var, 1 let, 2 const */
    fc_js_node *v = nnew(p, ND_VAR);
    if (v == (fc_js_node *)0) return (fc_js_node *)0;
    v->flags = kind;
    for (;;) {
        fc_js_node *d = nnew(p, ND_VARDECL);
        uint32_t len = 0;
        char *name;
        if (d == (fc_js_node *)0) return v;
        if (is_p(p, "[") || is_p(p, "{")) {
            d->a = parse_pattern(p);
        } else {
            if (pk(p)->kind != TK_IDENT) {
                perr(p, "expected variable name");
                return v;
            }
            name = parse_name(p, &len);
            if (name == (char *)0) return v;
            d->a = mk_ident_node(p, name, len);
        }
        if (eat_p(p, "="))
            d->b = parse_assignment(p);
        nlist_add(p, &v->list, d);
        if (!eat_p(p, ","))
            break;
    }
    return v;
}

static fc_js_node *parse_block(fcjs_parser *p) {
    fc_js_node *b = nnew(p, ND_BLOCK);
    if (b == (fc_js_node *)0) return (fc_js_node *)0;
    if (!expect_p(p, "{"))
        return b;
    while (!p->failed && !is_p(p, "}") && pk(p)->kind != TK_EOF) {
        fc_js_node *s = parse_statement(p);
        if (s != (fc_js_node *)0)
            nlist_add(p, &b->list, s);
    }
    expect_p(p, "}");
    return b;
}

static fc_js_node *parse_for(fcjs_parser *p) {
    expect_p(p, "(");
    if (is_p(p, ";")) {
        fc_js_node *f = nnew(p, ND_FOR);
        if (f == (fc_js_node *)0) return (fc_js_node *)0;
        p->i++;
        if (!is_p(p, ";")) f->b = parse_expression(p);
        expect_p(p, ";");
        if (!is_p(p, ")")) f->c = parse_expression(p);
        expect_p(p, ")");
        f->d = parse_statement(p);
        return f;
    }
    if (is_kw(p, "var") || is_kw(p, "let") || is_kw(p, "const")) {
        int kind = is_kw(p, "var") ? 0 : (is_kw(p, "let") ? 1 : 2);
        fc_js_node *decl;
        int old_no_in = p->no_in;
        p->i++;
        p->no_in = 1;
        decl = parse_var_decl(p, kind);
        p->no_in = old_no_in;
        if ((is_kw(p, "in") || is_kw(p, "of")) && decl->list.count == 1u) {
            fc_js_node *fi = nnew(p, ND_FORIN);
            int is_of = is_kw(p, "of");
            if (fi == (fc_js_node *)0) return (fc_js_node *)0;
            p->i++;
            fi->a = decl;
            fi->b = parse_expression(p);
            fi->flags = is_of ? 1 : 0;
            expect_p(p, ")");
            fi->d = parse_statement(p);
            return fi;
        }
        {
            fc_js_node *f = nnew(p, ND_FOR);
            if (f == (fc_js_node *)0) return (fc_js_node *)0;
            f->a = decl;
            expect_p(p, ";");
            if (!is_p(p, ";")) f->b = parse_expression(p);
            expect_p(p, ";");
            if (!is_p(p, ")")) f->c = parse_expression(p);
            expect_p(p, ")");
            f->d = parse_statement(p);
            return f;
        }
    }
    {
        int old_no_in = p->no_in;
        fc_js_node *init;
        p->no_in = 1;
        init = parse_expression(p);
        p->no_in = old_no_in;
        if (is_kw(p, "in") || is_kw(p, "of")) {
            fc_js_node *fi = nnew(p, ND_FORIN);
            int is_of = is_kw(p, "of");
            if (fi == (fc_js_node *)0) return (fc_js_node *)0;
            p->i++;
            fi->a = init;
            fi->b = parse_expression(p);
            fi->flags = is_of ? 1 : 0;
            expect_p(p, ")");
            fi->d = parse_statement(p);
            return fi;
        }
        {
            fc_js_node *f = nnew(p, ND_FOR);
            if (f == (fc_js_node *)0) return (fc_js_node *)0;
            f->a = init;
            expect_p(p, ";");
            if (!is_p(p, ";")) f->b = parse_expression(p);
            expect_p(p, ";");
            if (!is_p(p, ")")) f->c = parse_expression(p);
            expect_p(p, ")");
            f->d = parse_statement(p);
            return f;
        }
    }
}

static fc_js_node *parse_switch(fcjs_parser *p) {
    fc_js_node *sw = nnew(p, ND_SWITCH);
    if (sw == (fc_js_node *)0) return (fc_js_node *)0;
    expect_p(p, "(");
    sw->a = parse_expression(p);
    expect_p(p, ")");
    expect_p(p, "{");
    while (!p->failed && !is_p(p, "}") && pk(p)->kind != TK_EOF) {
        fc_js_node *c = nnew(p, ND_CASE);
        if (c == (fc_js_node *)0) return sw;
        if (eat_kw(p, "case")) {
            c->a = parse_expression(p);
            expect_p(p, ":");
        } else if (eat_kw(p, "default")) {
            c->a = (fc_js_node *)0;
            expect_p(p, ":");
        } else {
            perr(p, "expected case or default");
            break;
        }
        while (!p->failed && !is_p(p, "}") && !is_kw(p, "case") && !is_kw(p, "default") &&
               pk(p)->kind != TK_EOF) {
            fc_js_node *s = parse_statement(p);
            if (s != (fc_js_node *)0)
                nlist_add(p, &c->list, s);
        }
        nlist_add(p, &sw->list, c);
    }
    expect_p(p, "}");
    return sw;
}

static fc_js_node *parse_try(fcjs_parser *p) {
    fc_js_node *t = nnew(p, ND_TRY);
    if (t == (fc_js_node *)0) return (fc_js_node *)0;
    t->a = parse_block(p);
    if (eat_kw(p, "catch")) {
        if (is_p(p, "(")) {
            uint32_t len = 0;
            p->i++;
            t->b = mk_ident_node(p, pk(p)->str, pk(p)->len);
            (void)len;
            parse_name(p, &len);
            expect_p(p, ")");
        }
        t->c = parse_block(p);
    }
    if (eat_kw(p, "finally"))
        t->d = parse_block(p);
    return t;
}

static fc_js_node *parse_statement(fcjs_parser *p) {
    if (p->failed)
        return (fc_js_node *)0;
    if (is_p(p, ";")) {
        p->i++;
        return nnew(p, ND_EMPTY);
    }
    if (is_p(p, "{"))
        return parse_block(p);
    if (is_kw(p, "var") || is_kw(p, "let") || is_kw(p, "const")) {
        int kind = is_kw(p, "var") ? 0 : (is_kw(p, "let") ? 1 : 2);
        fc_js_node *v;
        p->i++;
        v = parse_var_decl(p, kind);
        semicolon(p);
        return v;
    }
    if (is_kw(p, "class")) {
        p->i++;
        return parse_class_node(p, 1);
    }
    if (is_kw(p, "async") && pk_at(p, 1)->kind == TK_IDENT &&
        strcmp(pk_at(p, 1)->str, "function") == 0) {
        fc_js_node *fn;
        p->i += 2u;
        fn = parse_function_node(p, 0);
        if (fn != (fc_js_node *)0)
            fn->flags |= 12;
        return fn;
    }
    if (is_kw(p, "function")) {
        fc_js_node *fn;
        p->i++;
        fn = parse_function_node(p, 0);
        if (fn != (fc_js_node *)0)
            fn->flags |= 4; /* declaration */
        return fn;
    }
    if (is_kw(p, "if")) {
        fc_js_node *n = nnew(p, ND_IF);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        p->i++;
        expect_p(p, "(");
        n->a = parse_expression(p);
        expect_p(p, ")");
        n->b = parse_statement(p);
        if (eat_kw(p, "else"))
            n->c = parse_statement(p);
        return n;
    }
    if (is_kw(p, "while")) {
        fc_js_node *n = nnew(p, ND_WHILE);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        p->i++;
        expect_p(p, "(");
        n->a = parse_expression(p);
        expect_p(p, ")");
        n->b = parse_statement(p);
        return n;
    }
    if (is_kw(p, "do")) {
        fc_js_node *n = nnew(p, ND_DO);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        p->i++;
        n->b = parse_statement(p);
        if (!eat_kw(p, "while")) perr(p, "expected while after do");
        expect_p(p, "(");
        n->a = parse_expression(p);
        expect_p(p, ")");
        semicolon(p);
        return n;
    }
    if (is_kw(p, "for")) {
        fc_js_node *n;
        p->i++;
        n = parse_for(p);
        return n;
    }
    if (is_kw(p, "switch")) {
        p->i++;
        return parse_switch(p);
    }
    if (is_kw(p, "try")) {
        p->i++;
        return parse_try(p);
    }
    if (is_kw(p, "return")) {
        fc_js_node *n = nnew(p, ND_RETURN);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        p->i++;
        if (!is_p(p, ";") && !is_p(p, "}") && pk(p)->kind != TK_EOF && !pk(p)->nl_before)
            n->a = parse_expression(p);
        semicolon(p);
        return n;
    }
    if (is_kw(p, "break") || is_kw(p, "continue")) {
        int is_break = is_kw(p, "break");
        fc_js_node *n = nnew(p, is_break ? ND_BREAK : ND_CONTINUE);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        p->i++;
        if (pk(p)->kind == TK_IDENT && !pk(p)->nl_before && !kw_is_reserved(pk(p))) {
            uint32_t len = 0;
            n->str = parse_name(p, &len);
            n->slen = len;
        }
        semicolon(p);
        return n;
    }
    if (is_kw(p, "throw")) {
        fc_js_node *n = nnew(p, ND_THROW);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        p->i++;
        n->a = parse_expression(p);
        semicolon(p);
        return n;
    }
    /* labelled statement: identifier ':' */
    if (pk(p)->kind == TK_IDENT && !kw_is_reserved(pk(p)) && is_p_at(p, 1, ":")) {
        fc_js_node *n = nnew(p, ND_LABEL);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        n->str = arena_dup(p, pk(p)->str, pk(p)->len);
        n->slen = pk(p)->len;
        p->i += 2u;
        n->a = parse_statement(p);
        return n;
    }
    {
        fc_js_node *n = nnew(p, ND_EXPR_STMT);
        if (n == (fc_js_node *)0) return (fc_js_node *)0;
        n->a = parse_expression(p);
        semicolon(p);
        return n;
    }
}

fc_js_node * CPLUS_NULLABLE fcjs_parse(fc_js_vm *vm, const char *src, uint32_t len, fc_js_arena *arena, char *err, uint32_t err_cap) {
    fc_js_tokens toks;
    fcjs_parser p;
    fc_js_node *prog;
    int rc;
    (void)vm;
    memset(&p, 0, sizeof(p));
    p.arena = arena;
    p.err = err;
    p.err_cap = err_cap;
    if (err != (char *)0 && err_cap > 0u)
        err[0] = '\0';
    rc = fcjs_lex(src, len, &toks, err, err_cap);
    if (rc != 0) {
        fcjs_tokens_drop(&toks);
        return (fc_js_node *)0;
    }
    p.toks = &toks;
    prog = nnew(&p, ND_PROGRAM);
    if (prog != (fc_js_node *)0) {
        while (!p.failed && pk(&p)->kind != TK_EOF) {
            fc_js_node *s = parse_statement(&p);
            if (s != (fc_js_node *)0)
                nlist_add(&p, &prog->list, s);
        }
    }
    fcjs_tokens_drop(&toks);
    if (p.failed)
        return (fc_js_node *)0;
    return prog;
}
