# cflex tests

End-to-end and unit tests for the C+ lexer generator `cflex` (`apps/cflex`).

```sh
python3 -m pytest tests/cflex -q
# or directly:
python3 -m unittest discover -s tests/cflex -t tests/cflex -p 'test_*.py'
python3 tests/cflex/test_cflex.py -v
```

`test_cflex.py` builds `apps/cflex/bin/cflex` with `apps/cflex/build.sh` when it is
missing, then:

- **TestCli** — `--help`, `--version`, `--selftest`, bad options and missing files.
- **TestRegexToDfa** — deterministic state counts for known minimal automata through
  `--check --stats` (`[a-z]+` = 2 states / 2 classes, `(a|b)*abb` = 4, `a?b?c` = 4,
  `[0-9]{1,3}` = 4, `abc|abd`: 5 raw → 4 minimized, `a|b|c|d|e`: 6 → 2, `--no-minimize`,
  POSIX classes, negated classes, `.`, bounded/unbounded repetition, dumps).
- **TestSpecErrors** — 26 negative specs (exit code 2 plus the expected message and line
  number): unterminated class/quote/action/prologue, missing `%%`, redefined definitions,
  duplicate / unknown start conditions, undefined `{NAME}`, nullable patterns, reversed
  ranges, out-of-range repetitions, bad escapes, missing actions, `|` on the last rule,
  duplicate `<<EOF>>`, too many start conditions, unsupported directives, and the warning
  for unknown `%option`.
- **TestSpecStats** — rule/EOF/macro/start-condition counts, JSON `--report`, `--dump-tables`,
  `--check` writes nothing, default output name, `-o -` stdout.
- **TestGeneratedLexer** — compiles a "kitchen sink" lexer generated from a spec with
  macros, `{m,n}`, `|` inheritance, `^`/`$` anchors, longest match, nested block comments,
  string state push/pop, `<<EOF>>` and line numbers, using `c+` in default safe mode. Ten
  behavioural assertions, a >64 KB input for the buffer-growth path, and a header
  double-include compile check.
- **TestUnmatchedModes** — the generated scanner's `error` (exit 2 + "scanner jammed"),
  `echo` and `skip` behaviour.
- **TestExampleSpecs** — `examples/tokens.l` and `examples/wc.l` generated, compiled and run.

The C+ compiler is taken from `$CPLUS`, `~/.capy/work/cplus-sdk/bin/c+`, or `PATH`.
