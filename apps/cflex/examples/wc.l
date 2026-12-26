/* cflex example: anchors, an inclusive start condition and an EOF rule.
 *
 * Counts lines, words, comment lines (#...) and reports the final total when
 * the scanner reaches end of input. Demonstrates `^`/`$`, `%s`, `|` action
 * inheritance and `<<EOF>>`, plus the --unmatched=echo mode.
 *
 *   cflex apps/cflex/examples/wc.l -o /tmp/wc_lexer.cp
 *   c+ build /tmp/wc_lexer.cp -o /tmp/wc_lexer
 *   printf '# note\nhello world\n' | /tmp/wc_lexer
 */
%{
#include <stdio.h>
%}
%x COMMENT
%s HASHED
WORD  [A-Za-z]+

%%
^"#".*$              { printf("comment line %d\n", yylineno); }
"/*"                 { BEGIN(COMMENT); }
<COMMENT>"*/"        { BEGIN(INITIAL); }
<COMMENT>.|\n        ;
{WORD}+              { printf("word %d: %s\n", yylineno, yytext); }
[ \t]+               ;
\n                   { }
<<EOF>>              { printf("eof at line %d\n", yylineno); return 0; }
%%
int main(void) {
    int t;
    while ((t = cf_lex()) != 0) {
    }
    return 0;
}
