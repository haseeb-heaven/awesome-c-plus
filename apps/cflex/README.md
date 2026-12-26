# cflex — lex/flex-style lexer generator in Modern C+

cflex reads a flex-style specification and emits a self-contained **Modern C+** scanner:
regular expressions are parsed into an AST, compiled to a Thompson NFA, determinized with
subset construction, minimized with Moore partition refinement and compressed into
character-equivalence-class tables. The generated lexer does longest-match scanning,
supports start conditions (inclusive and exclusive) with a state stack, `^`/`$` anchors
and `<<EOF>>` rules, and compiles in the C+ compiler's default safe mode — no `--legacy-c`.

![cflex terminal session](../../docs/screenshots/cflex/session.png)

## Why C+

The whole generator is a single C+ program (`.cp` + `.hp` modules) built with `c+`
0.4.0-alpha: checked allocators, `class` buffers with `drop()` destructors, and every array
access in bounds-checked safe mode. The output it generates is also C+: the same compiler
that builds cflex builds the lexers it produces.

## Build and run

```sh
bash apps/cflex/build.sh            # macOS / Linux -> bin/cflex, dist/cflex-macos-arm64
apps/cflex/bin/cflex --version      # cflex 1.0.0
apps/cflex/bin/cflex --selftest     # 30 internal checks (regex -> DFA -> emitter)
```

Windows: `build.ps1` builds `bin\cflex.exe` with the C+ Windows SDK (not executed here).

## Usage

```sh
cflex spec.l -o lexer.cp --header lexer.hp
c+ build lexer.cp -o lexer -I .
printf 'if (x1 == 42) /* c */ while (y) { x1 + 1; }' | ./lexer
```

`examples/tokens.l` (with `examples/tokens.hp`) is a complete C-like tokenizer:

```
IF       line=1   text='if'
LPAREN   line=1   text='('
ID       line=1   text='x1'
EQ       line=1   text='=='
INT      line=1   text='42' value=42
...
```

`examples/wc.l` demonstrates anchors, an inclusive start condition, `|` action
inheritance and an `<<EOF>>` rule.

### Options

| Option | Meaning |
| --- | --- |
| `-o, --output FILE` | generated C+ lexer (`-` for stdout; default `<spec>.cp`) |
| `--header FILE` | also write a C+ header with the scanner API and start-condition macros |
| `--unmatched error\|echo\|skip` | what to do on an unmatched byte (default `error`: message on stderr + exit 2) |
| `--no-minimize` | skip DFA minimization |
| `--check` | validate the spec only, write no files |
| `--stats` | automaton statistics (NFA/DFA state counts, classes, table bytes) |
| `--report FILE` | JSON report (same numbers, machine readable) |
| `--dump-nfa`, `--dump-dfa`, `--dump-tables` | textual dumps of each stage / the emitted tables |
| `--quiet`, `--selftest`, `-h/--help`, `-V/--version` | the usual |

Exit codes: `0` ok, `1` usage/I-O error, `2` spec error (with `file:line: error: ...`),
`3` internal failure.

## Spec format

```
%{
#include "tokens.hp"        /* prologue, copied to the generated lexer */
%}
DIGIT [0-9]                  /* definitions (macros) */
ID    [a-zA-Z_][a-zA-Z0-9_]*
%x COMMENT                   /* exclusive start condition */
%s EXTRA                     /* inclusive start condition */
%option noyywrap yylineno
%%
"if"              { return TOK_IF; }
{DIGIT}+          { yylval = atol(yytext); return TOK_INT; }
"/*"              { BEGIN(COMMENT); }
<COMMENT>"*/"     { BEGIN(INITIAL); }
<COMMENT>.|\n     { }
^"#".*$           { /* only at beginning of line, up to end of line */ }
<<EOF>>           { return 0; }
[ \t\r\n]+        { }
%%
/* epilogue: main(), helper functions, ... */
```

### Generated lexer API

The generated `.cp` defines and the `--header` declares:

- `int cf_lex(void)` / `int yylex(void)` — returns the token the action `return`s, `0` at end of input.
- `yytext` (`const char *`), `yyleng`, `yylineno` (1-based line of the token), `yylval` (`long`) — flex-compatible names.
- `cf_sc` (also `YY_START`), `cf_begin(sc)` / `BEGIN(sc)`, `cf_push_state(sc)`, `cf_pop_state()`, `cf_top_state()`
  (plus flex aliases `yy_push_state`, `yy_pop_state`, `yy_top_state`), `cf_echo()` / `ECHO`.
- `cf_set_input(FILE *fp)` to switch the input stream, `cf_reset()` to rewind the current one.
- `cf_push_state`/`cf_pop_state` use a 64-entry stack; overflow/underflow are fatal with exit code 2.

Input is read into memory once on the first `cf_lex()` call and scanned with a
character-class compressed transition table (`cf_tbl_trans`, `cf_tbl_ec`, accept lists,
start states, per-rule anchor flags).

## Feature and compatibility matrix (vs flex 2.6.4)

| Feature | cflex | Notes |
| --- | --- | --- |
| Definitions (`NAME pattern`), `%{ %}` prologue, epilogue | ✅ | macro expansion is recursive with a depth limit |
| Literals `"..."`, escapes `\n \t \r \f \v \a \b \xHH \ooo`, `.` (not newline) | ✅ | |
| Character classes `[...]`, ranges, `[^...]`, POSIX `[[:name:]]` | ✅ | `alpha digit alnum space blank upper lower xdigit punct print graph cntrl` |
| `*`, `+`, `?`, `{m}`, `{m,}`, `{m,n}`, `( )`, `\|` alternation | ✅ | `{m,n}` up to 200; empty alternatives rejected |
| Longest match, earliest-rule tie break | ✅ | |
| Start conditions `%x`/`%s`, `<SC1,SC2>`, `<*>`, `BEGIN`, push/pop stack | ✅ | up to 32 start conditions |
| `^` beginning-of-line and `$` end-of-line anchors | ✅ | rule-level anchors, evaluated at accept time |
| `<<EOF>>` rules | ✅ | one per start condition |
| `|` action inheritance | ✅ | inherits the next rule's action |
| `%option noyywrap/yylineno/nodefault/...` | ⚠️ accepted and ignored | unknown options warn; behaviour is always noyywrap/lines-on/error-on-unmatched |
| `--unmatched error\|echo\|skip` | ✅ | cflex extension replacing the default `ECHO` rule |
| Trailing context `r/s` | ❌ | rejected with a clear error (not silently miscompiled) |
| `(?i:...)`, `(?x:...)` and other inline flags | ❌ | no case-insensitive / extended syntax |
| `yymore()`, `yyless(n)`, `unput()`, `REJECT`, `yymore` | ❌ | not generated |
| `%array` / `%pointer` of `yytext` | ❌ | `yytext` is always a pointer into the input buffer |
| `yywrap()`, `yyin`/`yyout` globals | ❌ | use `cf_set_input(FILE *)`; `yytext` is a pointer, not an array |
| `%option reentrant`, multiple scanner instances | ❌ | one global scanner state per generated file |

## Tests

```sh
python3 -m pytest tests/cflex -q            # 72 tests
python3 -m unittest discover -s tests/cflex -t tests/cflex -p 'test_*.py'
```

The suite covers regex → DFA state counts for known minimal automata (`[a-z]+` = 2 states,
`(a|b)*abb` = 4, `a{2,}` = 4, `abc|abd`: 5 raw → 4 minimized, `a|b|c|d|e`: 6 → 2),
minimization vs `--no-minimize`, character classes, 30+ negative specs (bad regex, nullable
patterns, undefined definitions, unknown start conditions, missing `%%`, duplicate rules,
unterminated classes/actions/comments), table dumps, JSON report, and end-to-end runs of
generated lexers compiled with `c+` in default safe mode: keywords vs longest match, `|`
actions, anchors, nested block comments, string state push/pop, repetition, >64 KB input
(buffer growth), EOF rules and all three `--unmatched` modes.

## Benchmark

Measured on this Apple Silicon MacBook Pro (macOS arm64) against flex 2.6.4 + clang `-O2`
([full method and numbers](../../benchmarks/cflex/results.md)):

| Workload | cflex | flex 2.6.4 | Comparison |
| --- | ---: | ---: | --- |
| 160-rule spec → tables | 191.64 ms median | 30.09 ms | **6.4x slower**; 3,066 NFA → 787 minimized DFA states, 24 classes, 85,992 B tables |
| Tokenize 6.4 MB C-like corpus (1,138,412 tokens, identical counts) | 241.60 ms (26.6 MB/s), 116,088 B binary | 64.72 ms (99.4 MB/s), 52,744 B | **3.73x slower** |

Reproduce: `python3 benchmarks/cflex/bench.py --runs 7`.

![cflex generated lexer and benchmark spec stats](../../docs/screenshots/cflex/generated-lexer.png)

## Source layout

- `src/cflex_core.hp` — checked allocators, `CfBuf`, `CfIntVec`, 256-bit char sets, hashing.
- `src/cflex_regex.hp` — flex pattern parser and regex AST.
- `src/cflex_nfa.hp` — Thompson NFA, subset construction, minimization, compressed tables.
- `src/cflex_gen.hp` — generated lexer/header emitter and the `--dump-*` renderers.
- `src/cflex.cp` — spec parser, CLI, JSON report, `--selftest`.
- `examples/` — runnable specs (`tokens.l`, `wc.l`) and the token header for the demo.
