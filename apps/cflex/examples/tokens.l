/* cflex example: a small C-like tokenizer.
 *
 * Generate, compile and run:
 *   cflex apps/cflex/examples/tokens.l -o /tmp/tokens_lexer.cp \
 *         --header /tmp/tokens_lexer.hp
 *   cp apps/cflex/examples/tokens.hp /tmp/tokens.hp
 *   c+ build /tmp/tokens_lexer.cp -o /tmp/tokens_lexer -I /tmp
 *   echo 'if (x1 == 42) while (y) { x1 + 1; }' | /tmp/tokens_lexer
 */
%{
#include <stdio.h>
#include <stdlib.h>
#include "tokens.hp"
%}
DIGIT [0-9]
ID    [a-zA-Z_][a-zA-Z0-9_]*
%x COMMENT

%%
"if"              { return TOK_IF; }
"else"            { return TOK_ELSE; }
"while"           { return TOK_WHILE; }
{DIGIT}+          { yylval = atol(yytext); return TOK_INT; }
{ID}              { return TOK_ID; }
"=="              { return TOK_EQ; }
"+"               { return TOK_PLUS; }
"-"               { return TOK_MINUS; }
"*"               { return TOK_STAR; }
"("               { return TOK_LPAREN; }
")"               { return TOK_RPAREN; }
";"               { return TOK_SEMI; }
"{"               { return TOK_LBRACE; }
"}"               { return TOK_RBRACE; }
"/*"              { BEGIN(COMMENT); }
<COMMENT>"*/"     { BEGIN(INITIAL); }
<COMMENT>.|\n     { }
[ \t\r\n]+        { }
%%
static const char *tok_name(int t) {
    switch (t) {
        case TOK_IF: return "IF";
        case TOK_ELSE: return "ELSE";
        case TOK_WHILE: return "WHILE";
        case TOK_INT: return "INT";
        case TOK_ID: return "ID";
        case TOK_EQ: return "EQ";
        case TOK_PLUS: return "PLUS";
        case TOK_MINUS: return "MINUS";
        case TOK_STAR: return "STAR";
        case TOK_LPAREN: return "LPAREN";
        case TOK_RPAREN: return "RPAREN";
        case TOK_SEMI: return "SEMI";
        case TOK_LBRACE: return "LBRACE";
        case TOK_RBRACE: return "RBRACE";
        default: return "TOKEN";
    }
}

int main(void) {
    int t;
    while ((t = cf_lex()) != 0) {
        printf("%-8s line=%-3d text='%.*s'", tok_name(t), yylineno, yyleng, yytext);
        if (t == TOK_INT)
            printf(" value=%ld", yylval);
        printf("\n");
    }
    return 0;
}
