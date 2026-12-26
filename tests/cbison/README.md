# cbison tests

End-to-end and unit tests for the C+ LALR(1) parser generator `cbison` (`apps/cbison`).

```sh
python3 -m pytest tests/cbison -q
# or directly:
python3 -m unittest discover -s tests/cbison -t tests/cbison -p 'test_*.py'
python3 tests/cbison/test_cbison.py -v
```

`test_cbison.py` builds `apps/cbison/bin/cbison` with `apps/cbison/build.sh` when it is
missing (and `apps/cflex/bin/cflex` for the JSON integration tests), then:

- **TestCli** — `--help`, `--version`, `--selftest`, bad options and missing files.
- **TestConflicts** — ambiguous expression grammar (4 shift/reduce, 7 states),
  precedence resolution (0 unresolved, 4 resolved), dangling else (1), reduce/reduce (1),
  `%nonassoc` resolved to an error entry, `%prec` override, LALR(1)-not-SLR(1) grammar
  (0 conflicts), and `%expect` / `%expect-rr` matching and mismatching (exit 2).
- **TestGrammarErrors** — 25 negative grammars with line numbers: missing `%%`, undefined
  symbols, duplicate `%token` / precedence, unknown `%prec`, unsupported directives,
  unterminated prologue / action / char literal, missing `;` / `:`, bad `$n` (`$0`, out of
  range, `$x`), location and typed references, `%start` mistakes, empty grammar, comments.
- **TestDumps** — `--dump-states` (items with lookaheads, shifts, gotos), `--dump-tables`
  (the emitted C arrays), `--stats` counts, token codes starting at 258, `--report` text,
  `--check` writes nothing, default output name, `-o -`, header contents and include.
- **TestGeneratedCalc** — `examples/calc.y` generated, compiled with `c+` and run:
  precedence and parentheses, left associativity, unary minus precedence, division by
  zero, syntax-error exit code and line number, lexer error, blank lines.
- **TestGeneratedParsers** — four more generated parsers run end to end: `%right`
  (`2^3^2 = 512`), `%left`, `%nonassoc` (a chain is a syntax error), mid-rule actions,
  empty productions, and the default `yyerror` (without `CFP_USER_YYERROR`).
- **TestJsonIntegration** — `examples/json.y` parsed by cbison plus `examples/json.l`
  compiled by cflex into one driver: scalar values, objects/arrays (value counts),
  number forms, multi-line whitespace, and six invalid documents that must fail with a
  syntax error and exit code 1.

The C+ compiler is taken from `$CPLUS`, `~/.capy/work/cplus-sdk/bin/c+`, or `PATH`.
