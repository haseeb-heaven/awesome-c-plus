# cplus-anything — LLM porting skill + checker + differential harness

A self-contained porting kit for translating code from Python, JavaScript,
TypeScript, Ruby, Go or Rust into **idiomatic C+** (safe slices instead of raw
pointers, arenas, `drop()` cleanup), then proving the port behaves identically.

| Piece | File | What it does |
| --- | --- | --- |
| Porting skill | [`SKILL.md`](SKILL.md) | The instructions an LLM follows: workflow, type/idiom map, per-language recipes, C+ 0.3.3-alpha compiler quirks, definition of done |
| Checker CLI | `src/main.cp` → `bin/cplus-anything` | Deterministic scanner (44 rules) that finds porting hazards and emits a **C+ port checklist** in Markdown, plain text or JSON |
| Differential harness | `scripts/difftest.py` | Runs the original Python function and the compiled C+ port on the same cases and compares outputs |
| Worked example | `examples/slugify/` | `slugify.py` → `slugify.cp` (`class` + `drop()`, `Slice` views) with 16 diff-tested cases |
| Sample input | `examples/sample_original.py` + `examples/sample_checklist.md` | A realistic Python helper and the checklist the checker generates for it |

## Why C+

- The checker is a single ~50 KiB binary with a ~2.5 ms cold start: it can run
  as a pre-commit hook or in CI without any runtime.
- Everything it reports maps to C+'s actual safety features: `slice<T>` views
  and compiler-inserted bounds checks instead of raw pointer arithmetic,
  non-nullable pointers (`CPLUS_NULLABLE` where needed), `class` + `drop()`
  owners instead of manual frees, arenas instead of ad-hoc allocation.
- Output is byte-deterministic (no clock, no randomness, sorted rules) so
  checklists can be diffed and cached.

## Build

Requires the C+ compiler (`c+` v0.3.3-alpha) and a POSIX system.

| OS | Command |
| --- | --- |
| macOS / Linux | `sh build.sh` (builds the checker, the slugify port, and copies `dist/cplus-anything-macos-arm64`) |
| Windows | **unsupported for the checker** — it uses POSIX `<regex.h>` and `getline`; use WSL/Linux, or run `scripts/difftest.py` (pure Python) directly. Documented in `build.ps1`. |

`build.sh` compiles the checker with `c+ build src/main.cp --release` in the
compiler's default checked mode, with the shared rule/finding/report model and
scanner entry points declared in `src/cplus_anything.h`. The worked example
builds the same way with no warnings:

```sh
c+ build examples/slugify/slugify.cp --release -o bin/slugify-port
```

## Checker usage

```sh
cplus-anything scan [--format markdown|json|text] [--lang auto|python|js|ts|ruby|go|rust|c] \
                    [--min-severity low|medium|high] [--fail-on high|medium|never] <file>...
cplus-anything rules [--format markdown|json|text]
cplus-anything version | help
```

```sh
bin/cplus-anything scan examples/sample_original.py            # markdown checklist (excerpts in examples/sample_checklist.md)
bin/cplus-anything scan --format json --fail-on high src/*.py  # CI gate: exit 1 on any high finding
bin/cplus-anything rules --format markdown                     # all 44 rules + C+ guidance
```

Each finding carries a rule id, severity, line number, the matched line, and
the C+ replacement. The checklist section deduplicates rules into actionable
`- [ ]` items and always appends the generic C+ port checklist (signatures,
`drop()` ownership, arena allocation, bounds-checked indexing, error handling,
differential test).

Exit codes: `0` ok · `1` `--fail-on` threshold hit · `2` usage · `3`
unreadable file. Queues of rules: Python (8), JS/TS (10), Ruby (8), Go (8),
Rust (7), existing C (4) — slices, dicts, closures, mutable defaults, dynamic
property lookup, regex, `this`, prototype inheritance, blocks, `send`, `nil`,
`unsafe`, `defer`, goroutines, interfaces, `Result`/`?`, macros, iterators,
`malloc`/`strcpy`/casts/`goto`, and more.

### blood-anything parity commands

The original **blood-anything** (vincentkoc) works on functions: it lists
candidates, classifies them as `automatic` / `needs_types` / `manual`, and
offers a guide, a doctor and a self-test. Those commands are available here:

| Command | What it does |
| --- | --- |
| `cplus-anything analyze [root] [--json]` | list top-level functions across a folder without executing code |
| `cplus-anything plan [root] [--json\|--format markdown\|text]` | classify every function as `automatic`, `needs_types` or `manual`, with the reason |
| `cplus-anything guide [workflow\|semantics\|verification\|delivery]` | the bundled porting guide (offline) |
| `cplus-anything doctor` | check the C+ compiler, clang and python3 |
| `cplus-anything selftest` | verify the planner on planted cases (5 checks) |
| `cplus-anything worth-it <script.py>` | profile a Python workload with cProfile to find the porting ceiling |

```sh
bin/cplus-anything plan examples                    # markdown table + counts
bin/cplus-anything plan examples --json | python3 -m json.tool
bin/cplus-anything selftest
```

## Differential harness

```sh
python3 scripts/difftest.py \
  --python examples/slugify/slugify.py --function slugify \
  --cplus-src examples/slugify/slugify.cp \
  --cases examples/slugify/cases.json
```

- Cases file: a JSON list of argument lists (or `{"cases": [...]}`).
- Protocol: the C+ port reads **one case per stdin line** (arguments
  tab-separated) and prints **one result line** per input.
- `--cplus-src` builds the port with `c+ build … --release` in a temp dir on
  every run; `--cplus-bin` reuses a prebuilt binary. `--tol` compares floats
  numerically; `--json` emits a machine-readable report; `--quiet` prints only
  the summary. Exit `0` only when every case matches, `1` on mismatch, `2` on
  usage/build errors.

Worked example output on this machine:

```
differential test: slugify (Python) vs slugify.cp (C+)
  1  Hello, World!          hello-world    hello-world    PASS
  ...
 16  x-----y                x-y            x-y            PASS
16 cases · 16 passed · 0 failed · build 366 ms · run 5.8 ms · OK
```

## Tests

```sh
python3 tests/cplus-anything/test_cplus_anything.py -v
```

20 end-to-end tests covering every language's rules, TS+JS overlap, comment
skipping, `--lang` override, severity filtering, `--fail-on` modes, multi-file
text and Markdown output, missing-file exit 3, determinism (two runs
byte-identical), the ported example having zero high findings, and the
differential harness (worked example passes 16/16; a deliberately wrong port
`/bin/cat` is caught; JSON report shape; bad invocation). See
[`tests/cplus-anything/README.md`](../../tests/cplus-anything/README.md).

## Benchmark

Measured on this machine (Apple Silicon MacBook Pro, macOS 27.2.0, arm64) with
`python3 benchmarks/cplus-anything/bench.py --write`; full table in
[`benchmarks/cplus-anything/results.md`](../../benchmarks/cplus-anything/results.md):

| Operation | cplus-anything (C+ release) | Baseline |
| --- | ---: | ---: |
| Binary size | 51,360 B (50.2 KiB) | — |
| Cold start `version` (median of 30) | 2.48 ms | — |
| Scan one 8-line Python file (incl. process start) | 3.0 ms | — |
| Scan 120 files / 2,520 lines (median of 5) | 23 ms · 109,740 lines/s | Python regex baseline: 8 ms · 315,039 lines/s |
| JSON report size for the corpus | 558,282 B | — |
| difftest 16 cases (prebuilt port) | 47 ms | — |
| difftest 16 cases (c+ build + run) | 646 ms | — |

## Layout

```
apps/cplus-anything/
  SKILL.md                     LLM porting skill (the package's instructions)
  src/main.cp                  checker CLI (rules table, POSIX regex scan, 3 output formats)
  scripts/difftest.py          differential-test harness
  examples/slugify/            slugify.py, slugify.cp, cases.json, build.sh
  examples/sample_original.py  demo input for the checker
  examples/sample_checklist.md checklist generated for that input
  build.sh / build.ps1 / run.sh
```

## Screenshot

![cplus-anything checker output and differential test run](../../docs/screenshots/cplus-anything/cplus-anything-terminal.png)
