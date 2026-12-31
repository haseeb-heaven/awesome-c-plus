/*
 * Library embedding example: parse SQL with the csql-parser headers and walk
 * the AST directly, without going through the CLI.
 *
 *   c+ examples/embed.cp --release --default --no-werror --sanitize=none -I src -o bin/embed
 *   ./bin/embed 'SELECT id, name FROM users WHERE active = 1'
 */
#include "../src/csql.hp"

int main(int argc, char **argv) {
    SqlArena *ast = (SqlArena *)malloc(sizeof(SqlArena));
    if (!ast) return 2;
    *ast = SqlArena(CSQL_AST_ARENA_BYTES);
    if (!ast->is_ready()) return 2;
    g_ast = ast;
    const char *src = argc > 1 ? argv[1] : "SELECT 1";
    int len = (int)strlen(src);

    SNode *script = csql_try_parse(src, len, 1, 1);
    if (!script) {
        fprintf(stderr, "parse error at %d:%d: %s\n", g_err.line, g_err.col, g_err.msg);
        return 1;
    }
    printf("statements: %d\n", script->nv);
    if (script->nv) {
        SNode *first = script->v[0];
        if (first->kind == Q_SELECT && first->b->kind == Q_SELECT_CORE) {
            SNode *core = first->b;
            printf("first statement: SELECT with %d result column(s)\n", core->nv);
            if (core->nu > 0) {
                SNode *t = core->u[0];
                printf("first table: %.*s\n", t->kind == Q_TABLE ? t->v[0]->text.len : 0,
                       t->kind == Q_TABLE ? t->v[0]->text.p : "");
            }
            if (core->a) printf("has WHERE clause: yes\n");
        } else if (first->kind == Q_INSERT) {
            SNode *t = first->b;
            printf("first statement: INSERT into %.*s\n",
                   t->kind == Q_TABLE ? t->v[0]->text.len : 0,
                   t->kind == Q_TABLE ? t->v[0]->text.p : "");
        } else if (first->kind == Q_CREATE_TABLE) {
            printf("first statement: CREATE TABLE %.*s with %d definition(s)\n",
                   first->a->nv ? first->a->v[0]->text.len : 0,
                   first->a->nv ? first->a->v[0]->text.p : "", first->nv);
        }
    }
    OutBuf out = OutBuf();
    out.init();
    emit_pretty(script, &out);
    out.putc('\n');
    if (fwrite(out.p, 1, (size_t)out.n, stdout) != (size_t)out.n) return 2;
    return 0;
}
