# cshell-parser tests

End-to-end tests for the C+ `cshell-parser` (POSIX shell lexer, parser, AST and
pretty-printer). They build `apps/cshell-parser/bin/cshell-parser` if it is missing
and never touch the network.

```sh
python3 -m pytest tests/cshell-parser -q      # pytest
python3 -m unittest discover -s tests/cshell-parser   # unittest fallback
```

Coverage:

- `TestCli` — `--help`, `--version`, usage errors, stdin/`-`, file input, `--check`.
- `TestLexer` — token kinds, IO numbers, comments, line continuations, multi-line words.
- `TestAst` — AST shape for pipelines, `&&`/`||`, assignments, redirects, if/while/for/
  case, subshell/brace/functions, here-docs, word parts, parameter operators, nested
  command substitution, backquotes, arithmetic precedence/ternary/assignment, `$'…'`,
  JSON + S-expression output.
- `TestGolden` — golden JSON AST and golden pretty output for the grammar fixtures in
  `fixtures/*.sh` (`golden/*.json`, `golden/*.pretty.sh`).
- `TestPrettyRoundTrip` — `--pretty` is idempotent and preserves the AST (modulo
  positions/separators) for every fixture.
- `TestExecution` — end-to-end: for each `fixtures/exec/*.sh`, the original and its
  pretty-printed form are executed with `dash` and must produce identical stdout,
  stderr and exit code; glob semantics in words and `case` patterns are preserved.
- `TestNegative` — 24 `fixtures/negative/*.sh` with exact `line`/`col`/message
  expectations in `fixtures/negative/expected.json`, plus inline syntax errors. Fixtures
  that are POSIX syntax errors are also checked to be rejected by `dash -n`.
- `TestStatsAndBench` — `--stats`, `--bench N`, `--selftest`.
- `TestRepoScripts` — differential accept/reject verdict against `dash -n` for every
  shell script in the repository (bash-only scripts are rejected by both).
- `TestLibraryEmbed` — builds `apps/cshell-parser/examples/embed.cp` with `c+` and runs
  it to prove the library headers work outside the CLI.

Fixtures:

```
fixtures/*.sh              grammar fixtures (basic, control, functions, heredocs,
                           expansions, operators, extensions, complex)
fixtures/exec/*.sh         runnable scripts for dash execution equivalence
fixtures/negative/*.sh     invalid scripts + expected.json (line, col, message)
golden/                    golden JSON AST + pretty output per fixture
```

Regenerating goldens after an intentional AST/pretty change:

```sh
B=apps/cshell-parser/bin/cshell-parser
for f in tests/cshell-parser/fixtures/*.sh; do
  n=$(basename "$f" .sh)
  "$B" --json "$f" > "tests/cshell-parser/golden/$n.json"
  "$B" --pretty "$f" > "tests/cshell-parser/golden/$n.pretty.sh"
done
```
