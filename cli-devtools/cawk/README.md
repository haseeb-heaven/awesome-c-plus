# cawk — AWK core in C+

`cawk` is a from-scratch C+ reimplementation of Blood's `bawk 0.1.3` CLI.
It aims to reproduce Blood's observable behavior (stdout bytes, exit codes
and error wording) for the supported subset and to exercise C+'s ownership
and cleanup model instead of wrapping C code.

![cawk session](../../docs/screenshots/cawk/session.png)

## Build

```sh
./build.sh                # -> bin/cawk
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+` (or set `CPLUS`).

## Test and measure

```sh
python3 -m unittest tests/cawk/test_cawk.py -v   # end-to-end suite
CAWK_BLOOD=~/.capy/work/blood-bin/bawk-0.1.3/bawk python3 tests/cawk/differential.py
python3 benchmarks/cawk/bench.py                 # measured numbers
```

Benchmark against the CLI baseline harness in this repository
(`benchmarks/cli-ports/measure.py`):

```sh
cd benchmarks/cli-ports
python3 measure.py --binary /abs/path/to/cli-devtools/cawk/bin/cawk --tool cawk \
    --repeats 11 --corpus out/corpus --expect expected.json --label "c+ cawk"
```

## Supported surface

- Options: `-F sep` (escape decoding, tab shorthand, regex separator),
  `-v name=value` (escape decoding), `-f file` (repeatable), `--`,
  `--posix` (for `-F t`), `-safe`/`--safe`/`--sandbox` (accepted no-ops),
  `-h`/`--help`, `-V`/`--version`/`-version`.
- Program structure: `BEGIN`/`END` blocks, pattern-action rules, bare
  patterns (default print), bare actions, and `/start/,/end/` range
  patterns with per-rule range state.
- Records and fields: default whitespace splitting, `FS`/`OFS`/`ORS`,
  `$0`/`$n`/`$(expr)`, `NF` mutation, `NR`/`FNR`/`FILENAME`, multiple
  input files and explicit `-` for standard input.
- Statements: `print`, `printf` (flags, width, precision, numeric/string/
  char conversions), expression statements, blocks, `if`/`else`,
  `while`, `for (init; cond; step)`, `break`, `continue`, `next`, `exit`.
- Expressions: numbers, strings with awk escapes, regex literals,
  variables, fields, assignment and compound assignment, `++`/`--`,
  arithmetic, comparisons, `!`, `&&`/`||`, ternary, string concatenation,
  `~`/`!~`, and awk string/number comparison rules.
- Builtins: `length`, `substr`, `index`, `toupper`, `tolower`, `int`,
  `sqrt`.
- Error handling: Blood-style diagnostics and exit code 2 for bad
  options, missing files, division by zero, invalid field access,
  printf argument errors and syntax errors.

## Limits and hardening

- `printf` width and precision are capped at 1,000,000 like Blood; beyond that
  it reports `bawk: printf width or precision exceeds 1000000` and exits 2.
  Integer conversion writes directly to the output buffer, so large precisions
  cannot overflow a stack buffer.
- Field indices and `NF` are bounded to 0..1,048,576 (Blood's limit); larger or
  non-finite values fail with Blood's out-of-range diagnostics instead of
  coercing a `double` to `long`.
- Expressions nested more than 512 levels deep fail with
  `expression nesting too deep` instead of overflowing the parser/evaluator
  stack.
- `-F ''` splits records into individual characters, `//` is an empty
  match-all pattern, and a dynamic empty regex string is rejected, matching
  Blood.
- Read errors (for example a directory passed as an input file) report
  `bawk: I/O read error` and exit 2. Stdout write failures report
  `bawk: <stdout>: <reason>` and exit 2 instead of aborting.
- `length` and `toupper`/`tolower` are byte/ASCII based; Blood counts UTF-8
  code points and applies Unicode case mapping. This remains a known
  difference.

## Not implemented

User-defined functions, arrays and `for (k in a)`/`delete`, `getline`,
`nextfile`, output redirection and pipes, `sprintf`, `sub`/`gsub`,
`match`, `split`, `system`, `close`, `fflush`, command-line variable
assignments after the program text, `ARGV`/`ARGC`/`ENVIRON`, and
bitwise/extension builtins.

Regex syntax-error text comes from the platform libc `regcomp` wording
and therefore differs from Blood's built-in regex engine; behavior and
exit codes match.

## C+ features exercised

- Multiple `.hp` modules with include guards, pulled in by one `.cp` entry
  point.
- Class-based resource owners (`BwArena`, `BwRegexPool`, `BwOut`,
  `BwRecord`, `BwVars`, `BwReader`, `BwBuf`, `BwStrList`) with
  constructors and `drop()` methods lowered for early-return cleanup.
- Managed `string` values for owned dynamic text.
- Explicit C interop for `FILE*`, `regex_t` and libc parsing/math.
- Verified leak-free on normal, syntax-error, runtime-error, printf and
  field-mutation paths with macOS `leaks --atExit`.
