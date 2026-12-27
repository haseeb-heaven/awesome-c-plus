# cjq — JSON query tool in Modern C+ (port of Blood bjq 0.1.2)

cjq is a Modern C+ reimplementation of the Blood bjq 0.1.2 CLI. It preserves Blood's observable behaviour for the documented query subset and the full option surface, with strict RFC 8259 JSON parsing and no leaks on malformed input.

![cjq terminal session](../../docs/screenshots/cjq/session.png)

## Why C+

This port is written in Modern C+ (.cp entry point plus .hp modules) and is compared with its
Blood original on the same generated corpus: both binaries must produce the same SHA-256 output
before being timed. The original is [anomalyco/blood — apps/bjq](https://github.com/anomalyco/blood/tree/dev/apps/bjq),
release bjq 0.1.2 (the published macOS-arm64 binary used as the comparison baseline).

## Build and run

```sh
bash apps/cjq/build.sh             # macOS / Linux -> bin/cjq, dist/cjq-macos-arm64
apps/cjq/bin/cjq --version
```

Windows: `build.ps1` builds `bin/cjq.exe` with the C+ Windows SDK (not run on Windows here).

## Tests

```sh
python3 -m pytest tests/cjq -q
```

The suite builds the binary if needed and runs `tests/cjq/suite.py` (end-to-end CLI cases, stdout
bytes and exit codes) plus `tests/cjq/differential.py` — byte-for-byte comparison with the Blood
original when it is present at `~/.capy/work/blood-bin/bjq-0.1.2/bjq`.

## Benchmark

Digest-checked against Blood bjq 0.1.2 on the same generated corpus by
benchmarks/cli-ports/bench.py: both binaries produce the same SHA-256 output before timing
(see [benchmarks/cjq/results.md](../../benchmarks/cjq/results.md) and the combined
[benchmarks/cli-ports/results.md](../../benchmarks/cli-ports/results.md)).

| Binary | Bytes |
| --- | ---: |
| Blood bjq 0.1.2 (bjq) | 3,020,928 |
| C+ cjq | 317,776 (0.11x) |

Workload: bjq -c '.[] | select(.score >= 90) | {id, name}' data.json — output SHA-256
a4ee6a1fdddf3593e326e88f1e38d55f3c869d5bd513b682b25e2b57c2f1a7b6 (identical for Blood and C+).

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 43.56 ms | 22.27 ms | 0.51x faster |
| Peak RSS | 9,216 KiB | 6,976 KiB | 0.76x |
| Binary size | 3,020,928 bytes | 317,776 bytes | 0.11x |

Measured on this Apple Silicon MacBook Pro (macOS arm64), median of 25 end-to-end process runs.
Top-level `.[] | ...` filters stream array elements one at a time with a reusable arena, and the
common `select(.field OP literal) | {fields}` shape is fused into a single scan that keeps only
the referenced fields (peak RSS is now below Blood's reader).

## Supported options

`-c/--compact-output`, `-r/--raw-output`, `--raw-output0`,
`-j/--join-output`, `-S/--sort-keys`, `-s/--slurp`, `-R/--raw-input`,
`-n/--null-input`, `-e/--exit-status`, `-M/--monochrome-output`,
`--unbuffered`, `--tab`, `--indent N`/`--indent=N`, `-f/--from-file`,
`--arg`, `--argjson`, `--slurpfile`, `--rawfile`, `--args`, `--jsonargs`,
`-h/--help`, `-V/--version`, combined short flags such as `-Rs`, and `--`.

Exit codes: 0 success, 1 with `-e` when the last output is false or null,
2 CLI/file error, 3 filter syntax error, 4 with `-e` when nothing is emitted,
5 JSON parse or runtime query error.

## Query subset

- Navigation: identity `.`, fields `.name`, `."name"`, `.["name"]`,
  array index `.[n]` / `.[-n]`, iteration `.[]`, and optional `?`.
- Composition: pipe `|`, comma `,`, array constructor `[...]`, object
  constructors `{a, b}`, `{key: expr}`, `{"key": expr}`, `{$var}`, and
  alternative `//`.
- Literals: `null`, booleans, numbers, strings with JSON escapes and
  `\uXXXX` escapes.
- Comparisons: `==`, `!=`, `<`, `<=`, `>`, `>=` with jq type ordering and
  deep equality for arrays and objects.
- Builtins: `length` (UTF-8 code points for strings), `keys`, `type`,
  `empty`, `not`, `add`, `join(sep)`, `has(key)`, `select(cond)`,
  `map(f)`.
- Variables: `$name` from `--arg`/`--argjson`/`--slurpfile`/`--rawfile`, and
  `$ARGS` with `.positional` / `.named`.

## Limits and hardening

- JSON nesting is capped at 512 levels with a clean `nesting too deep`
  diagnostic; filter nesting is capped like Blood (64 levels, exit 3) so
  adversarial filters cannot overflow the parser stack.
- Numbers with huge exponents (for example `1e999`) keep their raw text for
  output like Blood, and comparisons treat the parsed value as infinite.
- `--raw-output0` rejects strings containing NUL bytes (exit 5) instead of
  writing an ambiguous record.
- Unreadable paths (including directories) report
  `Could not open file <path>: <reason>` and exit 2. Stdout write failures
  report `writing output failed` and exit 2.
- Leading-zero numbers (`01`) are rejected as strict RFC 8259; Blood accepts
  them as `1`. Invalid UTF-8 bytes inside strings are passed through rather
  than replaced with U+FFFD. Both remain documented differences.

## Not implemented

Arithmetic and boolean operators (`+ - * / %`, `and`, `or`), `if/then/else`,
recursive descent `..`, user-defined functions and `as` bindings, string
interpolation, regex functions, `try/catch`, `reduce`/`foreach`, `del`,
`path`, and jq's extended builtin library (`sort`, `group_by`, `unique`,
`flatten`, `range`, `contains`, `startswith`, `split`, etc.).

JSON diagnostics use the port's own strict messages rather than jq's exact
text, but exit codes and stdout behavior match Blood.

## C+ features exercised

- Multiple `.hp` modules with include guards (`cjq_json.hp`,
  `cjq_query.hp`, `cjq_run.hp`) and a single `.cp` CLI entry point.
- Arena-allocated JSON DOM with a depth cap (`BjArena`) and borrowed string
  slices for escape-free input.
- RAII classes (`BjArena`, `BjVars`, `BjBuf`, `BjStrVec`) whose `drop()`
  methods free resources on every exit path.
- Managed `string` values for string concatenation in `join` and `add`.
- Nullable pointers via `nullptr` and explicit C interop for `FILE*` and
  libc parsing.

Measured results: 292 end-to-end tests pass, 94/94 differential cases match
Blood bjq 0.1.2, line coverage is 2262/2262 (100.00%), and
`leaks --atExit` reports 0 leaked bytes on valid and malformed input.
