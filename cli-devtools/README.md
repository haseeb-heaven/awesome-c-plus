# C+ CLI tools ported from Blood

C+ ports of the [Blood](https://github.com/anomalyco/blood) CLI suite. Each port
is its own self-contained `.cp` program with a README, binary and differential
test suite in its own folder:

| C+ port | Source | Binary | Blood reference |
|---|---|---|---|
| cawk | `cawk/cawk.cp` | `build/cawk-rel` | bawk 0.1.3 |
| cjq | `cjq/cjq.cp` | `build/cjq-rel` | bjq 0.1.2 |
| ctools | `ctools/ctools.cp` | `build/ctools-rel` | blood-tools 0.2.1 |
| cgrep | `cgrep/cgrep.cp` | `build/cgrep` | bgrep 0.1.9 |
| cfd | `cfd/cfd.cp` | `build/cfd` | bfd 0.1.5 |
| cdu | `cdu/cdu.cp` | `build/cdu` | bdu 0.1.3 |

## Build, test, run

```sh
build.sh                      # build all six ports into build
sh tests/run_all.sh           # build all six + run the four e2e suites
sh tests/run_cli_tests.sh     # end-to-end tests for cgrep/cfd/cdu
sh coverage.sh                # LLVM line coverage over the cgrep/cfd/cdu e2e suite
```

`build.sh` builds every port with `build/c+` (or `CPLUS_BIN`) and the same
flags: `--release --default --no-werror --sanitize=none -I.`
(`ctools` also gets `-Ictools`, and cawk/cjq link libm with
`-l m` for Linux). Outputs are
`build/{cawk-rel,cjq-rel,ctools-rel,cgrep,cfd,cdu}`.
`tests/run_all.sh` exits non-zero if any suite fails.

The per-tool suites and shared coverage script live in `tests/`:

```sh
python3 tests/cawk_test.py
python3 tests/cjq_test.py
python3 tests/ctools_test.py
python3 tests/coverage.py --source cawk/cawk.cp \
    --test-script tests/cawk_test.py --env-var CAWK_BIN --scope cawk
```

The tools are emitted as standalone binaries linked against the C+ runtime.

## cgrep, cfd, cdu

C+ implementations of Blood's `bgrep` (0.1.9), `bfd` (0.1.5), and `bdu`
(0.1.3), exposed under the C+ names `cgrep`, `cfd`, and `cdu`. They cover the non-interactive feature set of each tool, match the
Blood binaries on overlapping workloads, and fail with exit code 2 on flags
that are not implemented instead of silently ignoring them.

### Supported flags

#### cgrep (port of Blood `bgrep 0.1.9`)

- Patterns: positional pattern, `-e/--regexp` (repeatable), `-f/--file`
  (repeatable), `-F/--fixed-strings`, `-i/--ignore-case`,
  `-S/--smart-case`, `-s/--case-sensitive`, `-w/--word-regexp`,
  `-x/--line-regexp`, `-v/--invert-match`.
- Output: `-n/--line-number`, `-N/--no-line-number`, `-H/--with-filename`,
  `-I/--no-filename`, `-c/--count`, `-l/--files-with-matches`,
  `--files-without-match`, `-o/--only-matching`, `--column`, `--vimgrep`,
  `-A/--after-context`, `-B/--before-context`, `-C/--context`,
  `-m/--max-count`, `-q/--quiet`, `--no-heading`.
- Files: `--files`, `--hidden`, `-u/--unrestricted`, `--no-ignore`, `-t/--type`,
  `-T/--type-not`, `-g/--glob`, `--type-list`, `-a/--text` (binary files),
  stdin when no path is supplied.
- Unsupported and rejected with exit 2: `--json`, `--replace`, `--zip`, `-U`,
  `-P`, heading/color/TUI controls, and any other flag not listed above.

#### cfd (port of Blood `bfd 0.1.5`)

- Matching: regex by default with a literal fast path, `--exact`,
  `--regex`, `--literal`, `-F/--fixed-strings`, `-i/--case-insensitive`,
  `-s/--case-sensitive`, `-g/--glob`, `-p/--full-path`.
- Filters: `-e/--extension` (repeatable, leading dot optional), `-t/--type`
  (`f/file`, `d/dir/directory`, `l/symlink`, `x/executable`, `e/empty`,
  `s/socket`, `p/pipe/fifo`, `b/block-device`, `c/char-device`),
  `-S/--size` (repeatable; `50b`, `+1k`, `-2m`, exact when unsigned),
  `--changed-within` / `--changed-before` (`Ns`, `Nmin`, `Nh`, `Nd`, `Nw`,
  `Nmo`, `Ny`), `-E/--exclude`, `--min-depth`, `--max-depth`,
  `--exact-depth`, `-H/--hidden`, `-u/--unrestricted`,
  `-I/--no-ignore`, `.gitignore` handling, `-L/--dereference`,
  `--no-follow`.
- Output: `-0/--print0`, `-a/--absolute-path`, `--relative-path`, `-1`,
  `--max-results`, `-q/--quiet`, `--has-results`, `--show-errors`,
  `-j/--threads` (accepted; traversal is single-threaded), `-h/--help`,
  `-V/--version`.
- Unsupported flags exit 2 with a message.

#### cdu (port of Blood `bdu 0.1.3`)

- Sizes and totals: `-a/--apparent`, `-b` (apparent bytes, block size 1),
  `-k`, `-m`, `-B/--block-size`, `-s/--summarize`, `-c/--total`,
  `-S/--separate-dirs`, `--inodes`, `--time`, `-h/--human-readable`,
  `--si`.
- Filtering and traversal: `-d/--max-depth`, `--min-bytes`, `-t` (threshold,
  signed), `-E/--exclude`, `-l/--count-links`, `-H/--dereference-args`,
  `-L/--dereference`, `-P/--no-dereference-args`, `-x/--one-file-system`,
  `--exclude-caches`, `--exclude-kernfs`, `-r/--read-only`, `--no-tui`,
  `-j/--threads` (accepted; scanning is single-threaded).
- Output: default ranked view, `--flat`, `--json`, `--paths-only`,
  `-0/--print0` (with `--paths-only`), `--top`, `--sort size|name|count`,
  `-h/--help`, `-V/--version`.
- Unsupported and rejected with exit 2: `--tree`, `--by-ext`,
  `-o/--export-json`, `-f/--import-file`.

### C+ features used

- All three tools are written as C+ classes with constructors and member
  methods, built with the workspace `c+` driver: `GrepMatcher`, `GrepRunner`,
  `GrepOutput`, `GrepOptions`, `GrepSlot` (cgrep); `BfdOptions`, `BfdMatcher`,
  `BfdFinder` (cfd); `BduOptions`, `BduScanner`, `EntryTable`, `InodeSet`
  (cdu).
- Shared helpers live in [cli_common.hp](cli_common.hp): `StrVec`, `SizeVec`,
  `ByteBuf`, and `IgnoreRules` are C+ classes with constructors that
  initialize their fields explicitly; `cli_parse_size`, `cli_parse_ulong`,
  `cli_glob_match`, `cli_human_iec`, `cli_join_path`, and path/error helpers
  are shared functions.
- Resource ownership is explicit and freed on every path: POSIX regex objects
  are released with `regfree`, directory handles with `closedir`, files with
  `fclose`, and heap buffers are released before early returns. Unsafe APIs
  are wrapped with bounds-checked path joins and allocation failure checks.
- Note: C+ does not implicitly run member-field constructors for class fields
  in this compiler version, so containing constructors call `init()` /
  `reset()` explicitly.

### Tests and coverage

`tests/run_cli_tests.sh` is an end-to-end suite of 323 checks (321 on
filesystems that cannot hold 2 PiB sparse files; those two print `SKIP`) over a
real fixture tree (hidden files, ignore rules, symlinks, hardlinks, FIFOs,
Unix sockets, empty files and directories, binary data, symlink loops, long
lines/options, permission failures, dangling links, and sparse-size units). It
checks exact stdout bytes, sorted output, exit codes, and error messages.

`coverage.sh` builds LLVM-instrumented binaries and runs the full e2e
suite. The C+ lowering rewrites classes/methods, so the report aligns lowered
lines back to the original source and unions coverage across all three tools.
Measured line coverage:

```
cdu/cdu.cp                     868/891   97.42%
cfd/cfd.cp                     600/616   97.40%
cgrep/cgrep.cp                 840/877   95.78%
cli_common.hp                  314/350   89.71%
TOTAL raw measured                2622/2734  95.90%
REACHABLE (after exclusions)      2622/2622 100.00%
```

The 112 excluded lines are individually listed by the coverage script with
reasons: allocation/overflow failure branches, defensive internal guards,
path-too-long joins, filesystem-race stat failures, system-specific mount /
kernfs checks, and I/O-failure returns whose behavior is exercised with
closed stdout. The script exits nonzero if any non-excluded line is uncovered
and reports the raw measured percentage separately from the reachable total.

### Differential results against Blood

All six ports are compared against the prebuilt Blood reference binaries
(`~/.capy/work/blood-bin/<tool>-<version>/<tool>`). Raw counts, the exact
commands and the benchmark tables are in
[tests/bench_results.md](tests/bench_results.md).

| C+ port | Blood reference | Differential check | Matched |
|---|---|---|---:|
| cawk | bawk 0.1.3 | `cawk_differential.py`: 48 cases (stdout bytes + exit code; stderr too on 11 error cases with exact-wording contract) | 48/48 |
| cjq | bjq 0.1.2 | `cjq_differential.py`: 94 cases (stdout bytes + exit code) | 94/94 |
| ctools | blood-tools 0.2.1 | `ctools_differential.py`: 26 cases (stdout + stderr bytes + exit code) | 26/26 |
| cgrep | bgrep 0.1.9 | benchmark workload digest (no case-by-case differential script) | 1/1 |
| cfd | bfd 0.1.5 | benchmark workload digest (no case-by-case differential script) | 1/1 |
| cdu | bdu 0.1.3 | benchmark workload digest (no case-by-case differential script) | 1/1 |

```sh
CAWK_BIN="$PWD/build/cawk-rel" \
CAWK_BLOOD="$HOME/.capy/work/blood-bin/bawk-0.1.3/bawk" \
    python3 tests/cawk_differential.py
CJQ_BIN="$PWD/build/cjq-rel" \
CJQ_BLOOD="$HOME/.capy/work/blood-bin/bjq-0.1.2/bjq" \
    python3 tests/cjq_differential.py
CTOOLS_BIN="$PWD/build/ctools-rel" \
CTOOLS_BLOOD="$HOME/.capy/work/blood-bin/blood-tools-0.2.1/blood-tools" \
    python3 tests/ctools_differential.py
```

### C+ vs Blood benchmark

Measured 2026-12-24 on a MacBook Pro (Apple M2, 8 cores, 8 GiB RAM, macOS 27.2.1)
with `benchmarks/measure.py --repeats 5 --min-seconds 10` over the fixed
corpus at `$HOME/.capy/work/cli-corpus`. Every timed sample lasted at least 10 s
(the harness calibrates an iteration count and tops a sample up when a run was
slowed by host contention), each run writes real output whose SHA-256 is checked
against `benchmarks/expected.json`, and C+ and Blood produced the same
digest for every tool. C+ binaries are `--release` builds from `build.sh`;
Blood binaries are the prebuilt `macos-arm64` releases. The host was shared with
other workloads during these runs (load average 12-30), so compare ratios and
treat the second-level medians as noisy:

| Port | Blood ref | C+ median s | Blood median s | C+ / Blood time | C+ bytes | Blood bytes | Digest |
|---|---|---:|---:|---:|---:|---:|---|
| cawk | bawk 0.1.3 | 0.0356 | 0.0212 | 1.68x slower | 291,528 | 1,332,672 | PASS |
| cjq | bjq 0.1.2 | 0.0520 | 0.0350 | 1.49x slower | 291,160 | 3,020,928 | PASS |
| ctools | blood-tools 0.2.1 | 0.0068 | 0.0380 | 0.18x (5.6x faster) | 273,528 | 369,648 | PASS |
| cgrep | bgrep 0.1.9 | 0.0329 | 0.0190 | 1.73x slower | 129,144 | 4,004,480 | PASS |
| cfd | bfd 0.1.5 | 0.0126 | 0.0089 | 1.42x slower | 110,048 | 1,599,088 | PASS |
| cdu | bdu 0.1.3 | 0.0087 | 0.0086 | 1.01x (parity) | 126,480 | 1,351,088 | PASS |

Before the optimisation pass the same harness measured 0.0722 s for cgrep and
0.0741 s for cawk; the pre-optimisation cfd (0.0106 s) and cdu (0.0080 s) are
unchanged code and land within host noise of the values above. Profiling put the
original gaps in the ports, not in the emitted code: the same byte loops compiled
by clang -O2 ran at the same speed as the generated C, and the hot paths carry no
extra runtime checks. What changed:

- cgrep: single case-sensitive literal searches mmap regular files, scan the whole
  buffer anchored on the rarest pattern byte, render output into one buffer and
  spread files across worker threads while preserving output order.
- cawk: `fread`-backed record reader, hashed variable table, direct NR/FNR
  counters, a `$N <op> NUM` evaluation fast path and single-pass numeric parsing.
- cjq: JSON object keys are borrowed slices, object members live in one array and
  `BjValue` shrank from 96 to 64 bytes (peak RSS 137 MB -> 70 MB).

Reproduction commands:

```sh
python3 benchmarks/gen_corpus.py "$HOME/.capy/work/cli-corpus"
python3 benchmarks/measure.py --binary "$PWD/build/cgrep" \
    --tool cgrep --repeats 5 --min-seconds 10 \
    --corpus "$HOME/.capy/work/cli-corpus" \
    --expect benchmarks/expected.json
python3 benchmarks/measure.py \
    --binary "$HOME/.capy/work/blood-bin/bgrep-0.1.9/bgrep" --tool bgrep \
    --repeats 5 --min-seconds 10 \
    --corpus "$HOME/.capy/work/cli-corpus" \
    --expect benchmarks/expected.json
```

Use each port's binary (`cawk-rel`, `cjq-rel`, `ctools-rel`, `cgrep`, `cfd`,
`cdu` under `build/`) and its port name for `--tool`; the corpus is generated
outside the repository so Blood and C+ do not see the repository's
`benchmarks/**/*.log` ignore rule differently.

### Known differences from Blood

- No interactive TUI, colors, headings, JSON streaming/replace/zip modes, or
  import/export formats (flags rejected explicitly).
- bfd traversal and bdu scanning are single-threaded even when `-j` is
  accepted; results and flags are otherwise equivalent.
- bfd directory apparent sizes are reported as 0 for `--apparent` to match
  Blood, and hardlinks are counted on first encounter.
- Ignore rules cover repository-style `.gitignore` files present in the
  walked tree; there is no global gitignore or config-file discovery.
- Blood `bgrep`/`bfd` read ignore files from parent directories up to the
  repository root; the C+ ports only read ignore rules inside the walked tree.
  On a corpus placed under `benchmarks/out/`, Blood therefore skips the
  `*.log` files ignored by the repository `.gitignore` and C+ does not; the
  benchmark runs on a corpus outside the repository for that reason.
- Path rendering differs on some flags: `bgrep --files` prints `alpha.txt` in
  Blood but `./alpha.txt` in C+, and `bfd --type f alpha .` prints
  `./alpha.txt` in Blood but `alpha.txt` in C+.
