/* cflex example: JSON lexer used by the cbison examples/json.y parser.
 *
 * Generate the parser header first (json_parser.hp defines the token codes),
 * then this lexer with --header, then compile json_lexer.cp.
 */
%{
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "json_parser.hp"
%}
DIGIT   [0-9]
INT     -?(0|[1-9]{DIGIT}*)
FRAC    ("."{DIGIT}+)?
EXP     ([eE][+-]?{DIGIT}+)?
STRINGX [^"\\\x00-\x1f]*

%%
[ \t\r\n]+                    { }
"{"                           { return '{'; }
"}"                           { return '}'; }
"["                           { return '['; }
"]"                           { return ']'; }
":"                           { return ':'; }
","                           { return ','; }
"true"                        { return TRUE; }
"false"                       { return FALSE; }
"null"                        { return NULLV; }
{INT}{FRAC}{EXP}              { return NUMBER; }
\"{STRINGX}\"                 { return STRING; }
[A-Za-z_][A-Za-z0-9_]*        { return 1; }
.                             { return 1; }
%%
