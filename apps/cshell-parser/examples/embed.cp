/*
 * Library embedding example: parse a shell snippet with the cshell-parser
 * headers and walk the AST without going through the CLI.
 *
 *   c+ examples/embed.cp --release --default --no-werror --sanitize=none -I src -o bin/embed
 *   ./bin/embed 'for f in *.c; do gcc "$f"; done'
 */
#include "../src/cshell.hp"

int main(int argc, char **argv) {
    ShellArena *ast = (ShellArena *)malloc(sizeof(ShellArena));
    if (!ast) return 2;
    *ast = ShellArena(CSHELL_AST_ARENA_BYTES);
    if (!ast->is_ready()) return 2;
    g_ast = ast;
    const char *src = argc > 1 ? argv[1] : "echo hi | cat";
    int len = (int)strlen(src);

    SNode *script = cshell_try_parse(src, len, 1, 1);
    if (!script) {
        fprintf(stderr, "parse error at %d:%d: %s\n", g_err.line, g_err.col, g_err.msg);
        return 1;
    }
    SNode *list = script->nv ? script->v[0] : nullptr;
    printf("top-level lists: %d, statements in first list: %d\n", script->nv, list ? list->nv : 0);
    if (list && list->nv) {
        SNode *first = list->v[0];
        printf("first statement kind: %d\n", (int)first->kind);
        if (first->kind == K_FOR) {
            printf("for-loop variable: %.*s, word count: %d\n", first->text.len, first->text.p, first->nw);
        }
        if (first->kind == K_PIPELINE) {
            printf("pipeline stages: %d\n", first->nv);
        }
    }
    TextBuf out = TextBuf();
    out.init();
    emit_pretty(script, &out);
    out.putc('\n');
    if (fwrite(out.p, 1, (size_t)out.n, stdout) != (size_t)out.n) return 2;
    return 0;
}
