# cjq — streaming JSON query tool in C+

`cjq` is a C+ reimplementation of the Blood `bjq 0.1.2` CLI. It preserves
Blood's observable behavior for the documented query subset and the full
option surface, with strict RFC 8259 JSON parsing and no leaks on malformed
input.

![cjq session](../../docs/screenshots/cjq/session.png)

## Build

```sh
./build.sh                # -> bin/cjq
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+` (or set `CPLUS`).

## Test and measure

```sh
python3 -m unittest tests/cjq/test_cjq.py -v     # end-to-end suite
CJQ_BLOOD=~/.capy/work/blood-bin/bjq-0.1.2/bjq python3 tests/cjq/differential.py
python3 benchmarks/cjq/bench.py                  # measured numbers
```

Benchmark against the CLI baseline harness in this repository
(`benchmarks/cli-ports/measure.py`):

```sh
cd benchmarks/cli-ports
python3 measure.py --binary /abs/path/to/cli-devtools/cjq/bin/cjq --tool cjq \
    --repeats 11 --corpus out/corpus --expect expected.json --label "c+ cjq"
```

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
