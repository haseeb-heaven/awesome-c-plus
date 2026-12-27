# cawk — AWK interpreter in Modern C+ (port of Blood bawk 0.1.3)

cawk is a from-scratch Modern C+ reimplementation of Blood's bawk 0.1.3 CLI. It reproduces Blood's observable behaviour (stdout bytes, exit codes and error wording) for the supported AWK subset and exercises C+'s ownership and cleanup model instead of wrapping C code.

![cawk terminal session](../../docs/screenshots/cawk/session.png)

## Why C+

This port is written in Modern C+ (.cp entry point plus .hp modules) and is compared with its
Blood original on the same generated corpus: both binaries must produce the same SHA-256 output
before being timed. The original is [anomalyco/blood — apps/bawk](https://github.com/anomalyco/blood/tree/dev/apps/bawk),
release bawk 0.1.3 (the published macOS-arm64 binary used as the comparison baseline).

## Build and run

```sh
bash apps/cawk/build.sh             # macOS / Linux -> bin/cawk, dist/cawk-macos-arm64
apps/cawk/bin/cawk --version
```

Windows: `build.ps1` builds `bin/cawk.exe` with the C+ Windows SDK (not run on Windows here).

## Tests

```sh
python3 -m pytest tests/cawk -q
```

The suite builds the binary if needed and runs `tests/cawk/suite.py` (end-to-end CLI cases, stdout
bytes and exit codes) plus `tests/cawk/differential.py` — byte-for-byte comparison with the Blood
original when it is present at `~/.capy/work/blood-bin/bawk-0.1.3/bawk`.

## Benchmark

Digest-checked against Blood bawk 0.1.3 on the same generated corpus by
benchmarks/cli-ports/bench.py: both binaries produce the same SHA-256 output before timing
(see [benchmarks/cawk/results.md](../../benchmarks/cawk/results.md) and the combined
[benchmarks/cli-ports/results.md](../../benchmarks/cli-ports/results.md)).

| Binary | Bytes |
| --- | ---: |
| Blood bawk 0.1.3 (bawk) | 1,332,672 |
| C+ cawk | 317,864 (0.24x) |

Workload: bawk -F '\t' '$3 >= 900 { sum += $3; n++ } END { printf "%d %.2f\n", n, sum / n }' records.tsv —
output SHA-256 043784dc28de28afa7e122192086b84842cdea1757382010c17b0e865f90ef7c (identical for Blood and C+).

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 22.06 ms | 15.72 ms | 0.71x faster |
| Peak RSS | 2,816 KiB | 1,984 KiB | 0.70x |
| Binary size | 1,332,672 bytes | 317,864 bytes | 0.24x |

Measured on this Apple Silicon MacBook Pro (macOS arm64), median of 25 end-to-end process runs.
The single-rule `$k OP NUM { accumulators }` filter is compiled into a tight record loop that
scans each record once, parses the compared field numerically and updates plain accumulators
without the general AST evaluator.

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
