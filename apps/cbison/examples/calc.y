/* cbison example: an arithmetic calculator with a hand-written lexer.
 *
 * Generate, compile and run:
 *   cbison apps/cbison/examples/calc.y -o /tmp/calc_parser.cp
 *   c+ build /tmp/calc_parser.cp -o /tmp/calc_parser
 *   printf '2 + 3 * 4\n(2 + 3) * 4\n-5 + 12 / 3\n' | /tmp/calc_parser
 *
 * The parser evaluates one expression per line and prints "= <value>".
 * Precedence and associativity come from %left / %right; unary minus uses an
 * explicit %prec.
 */
%{
#define CFP_USER_YYERROR 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int yylex(void);
static const char *calc_src = "";
static size_t calc_pos = 0;
static const char *calc_line_start = "";
%}

%token NUM
%left '+' '-'
%left '*' '/'
%right UMINUS

%%

input: /* empty */
     | input line
     ;

line: expr '\n'          { printf("= %ld\n", $1); }
    | '\n'               { }
    ;

expr: expr '+' expr      { $$ = $1 + $3; }
    | expr '-' expr      { $$ = $1 - $3; }
    | expr '*' expr      { $$ = $1 * $3; }
    | expr '/' expr      { if ($3 == 0) { yyerror("division by zero"); $$ = 0; } else { $$ = $1 / $3; } }
    | '-' expr %prec UMINUS { $$ = -$2; }
    | '(' expr ')'       { $$ = $2; }
    | NUM                { $$ = $1; }
    ;

%%
long yylval = 0;
int yylineno = 1;

int yyerror(const char *msg) {
    fprintf(stderr, "calc: %s at line %d\n", msg, yylineno);
    return 0;
}

int main(void) {
    static char buf[65536];
    size_t got = fread(buf, 1u, sizeof(buf) - 1u, stdin);
    buf[got] = '\0';
    calc_src = buf;
    calc_pos = 0u;
    calc_line_start = buf;
    int rc = yyparse();
    return rc == 0 ? 0 : 1;
}

static int calc_pending_nl = 0;

int yylex(void) {
    if (calc_pending_nl) {
        calc_pending_nl = 0;
        yylineno++;
    }
    for (;;) {
        while (calc_src[calc_pos] == ' ' || calc_src[calc_pos] == '\t' ||
               calc_src[calc_pos] == '\r')
            calc_pos++;
        char c = calc_src[calc_pos];
        if (c == '\0')
            return 0;
        if (c == '\n') {
            calc_pos++;
            calc_pending_nl = 1;
            return '\n';
        }
        if (c >= '0' && c <= '9') {
            long v = 0;
            while (calc_src[calc_pos] >= '0' && calc_src[calc_pos] <= '9') {
                v = v * 10 + (calc_src[calc_pos] - '0');
                calc_pos++;
            }
            yylval = v;
            return NUM;
        }
        calc_pos++;
        if (c == '+' || c == '-' || c == '*' || c == '/' || c == '(' || c == ')')
            return (int)(unsigned char)c;
        yyerror("unexpected character");
        return 0;
    }
}
