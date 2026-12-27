# cprof — sampling CPU profiler for C+ programs

`cprof` is a production-grade statistical CPU profiler written in Modern C+
(default safe mode, no `--legacy-c`). It launches a program, samples every
thread from a timer thread inside the process, unwinds the frame-pointer chain,
symbolises the captured program counters against the target's Mach-O symbol
table, and turns the result into inclusive/exclusive function times, a call
tree, folded stacks, JSON, and a self-contained SVG flame graph.

|  |  |
| --- | --- |
| **Language** | Modern C+ (C+ v0.4.0-alpha, safe mode) |
| **Binaries** | `apps/cprof/dist/cprof-macos-arm64` (release) + `dist/libcprof_agent.dylib` (sampling agent) |
| **Tests** | `tests/cprof/` — 17 end-to-end tests (pytest / unittest) |
| **Benchmarks** | `benchmarks/cprof/` — measured against macOS `sample` |
| **Screenshots** | `docs/screenshots/cprof/` |

![cprof sampling profile with call tree](docs/screenshots/cprof/profile-text.png)

## What it does

- **Launch and sample**: `cprof run ./prog args…` starts the target with the
  sampling agent injected through `DYLD_INSERT_LIBRARIES`. A detached timer
  thread wakes every `--sampling` milliseconds (default 5 ms, 200 Hz), calls
  `task_threads` on the process and reads `ARM_THREAD_STATE64` (`pc`, `fp`,
  `lr`) of every thread with `thread_get_state`.
- **Stack unwinding**: the frame-pointer chain is walked with
  `mach_vm_read_overwrite` (arm64 keeps frame pointers), yielding leaf-to-root
  program counters. Counters inside the main executable are converted to
  ASLR-independent offsets. Samples are written to a raw file as they are
  taken, so nothing is lost when `--duration` stops the target.
- **Symbolisation**: offsets are resolved with a built-in Mach-O parser
  (`__TEXT` segment + `LC_SYMTAB` nlist symbols), nearest-symbol lookup, no
  external tools. Static functions are included; the leading `_` is stripped.
- **Inclusive / exclusive time**: per function, the number and percentage of
  samples where it appears anywhere on the stack (inclusive) and where it is
  the leaf (exclusive). Recursive frames count once for inclusive time.
- **Call-tree aggregation**: stacks are merged into a tree (`--tree` prints it
  indented with percentages; `--json` includes it recursively).
- **Folded stacks**: `--folded` emits `root;…;leaf count` lines that
  `flamegraph.pl`, `inferno`, `speedscope` and friends accept directly.
- **Built-in SVG flame graph**: `--flamegraph FILE.svg` writes a
  self-contained flame graph (width proportional to inclusive samples, hover
  titles with sample counts and percentages, depth-coloured frame labels).
- **Reports**: text table (`--top N`), JSON (`--json`), folded (`--folded`),
  plus the SVG. In `--json`/`--folded` modes the target's own stdout is moved
  to stderr so stdout stays machine-readable.
- **Bounded runs**: `--duration SECS` profiles a window and terminates the
  target (SIGTERM, then SIGKILL); `--keep-samples FILE` preserves the raw
  captured stacks.
- **Built-in self test**: `cprof --selftest` checks the aggregator, call tree,
  folded output, JSON, SVG generator, sampling-spec parser and its own Mach-O
  symbol table (39 checks).

## Compatibility matrix

| Feature | Status |
| --- | --- |
| Launch a target and profile it (`cprof run`) | ✅ macOS 13+ |
| Timer-thread sampling of all process threads (`thread_get_state`) | ✅ arm64 |
| Frame-pointer stack unwinding | ✅ arm64 |
| Mach-O `LC_SYMTAB` symbolisation (static + external functions) | ✅ |
| Inclusive and exclusive time per function | ✅ |
| Call-tree aggregation (`--tree`, JSON) | ✅ |
| Text table with `--top N` | ✅ |
| Folded stacks (`--folded`) | ✅ |
| Built-in SVG flame graph (`--flamegraph`) | ✅ |
| JSON report (`--json`) | ✅ |
| `--sampling` interval (`5ms`, `10`, `200hz`; 1–1000 ms) | ✅ |
| `--duration SECS` (stop target after a window) | ✅ |
| `--keep-samples FILE` raw capture | ✅ |
| `--selftest` (39 built-in checks) | ✅ |
| Target exit status propagated when it finishes on its own | ✅ |
| Linux sampling (`LD_PRELOAD`/perf) | ❌ binary builds and runs `--selftest`, sampling is macOS-only |
| Windows native sampling | ❌ `build.ps1` builds the CLI; sampling is macOS-only |
| Attach to an already-running PID | ❌ needs `task_for_pid`/debugger entitlement; launch via `cprof run` instead |
| DWARF debug info, inlined functions, line numbers | ❌ symbol-table resolution only |
| Stripped binaries / universal (fat) Mach-O | ❌ symbols required; fat binaries are rejected |
| Per-thread break-out | ❌ samples are merged across threads |
| Hardware performance counters / CPU cycles | ❌ wall-clock timer sampling (sample counts, not cycles) |

Honest gaps: sampling is statistical and wall-clock based, so short runs get
few samples (use more rounds or a shorter `--sampling`). Unwinding relies on
frame pointers and stops when a frame chain leaves the main executable; in
C+ safe mode the runtime's checked-arithmetic helpers
(`___cplus_checked_add_i64`, `cplus_checked_result`) are real hot functions
and show up in the profile. Attaching to a running process and Linux/Windows
sampling are not implemented.

## Usage

```
cprof run [options] [--] PROGRAM [ARGS...]
cprof --selftest | --version | --help
```

| Option | Meaning |
| --- | --- |
| `--top N` | show the top N functions in the text table (default 20) |
| `--duration SECS` | stop the target after SECS seconds (default: until it exits) |
| `--sampling SPEC` | sampling interval: `5ms` (default), `10`, `200hz` (1–1000 ms) |
| `--tree` | include the aggregated call tree in the text report |
| `--json` | emit a JSON summary instead of the text table |
| `--folded` | emit folded stacks (root;…;leaf count) |
| `--flamegraph FILE` | write a self-contained SVG flame graph to FILE |
| `--keep-samples FILE` | keep the raw captured samples at FILE |

Exit status: `0` ok, `1` runtime failure (no samples, unreadable binary, …),
`2` usage error. Environment: `CPROF_AGENT_LIB` overrides the agent library
path (default: `libcprof_agent.dylib` next to the binary).

### Examples

```sh
# build the example C+ workload and profile it
c+ apps/cprof/examples/workload.cp --release --default --no-werror --sanitize=none -o /tmp/workload
apps/cprof/bin/cprof run --top 10 --tree /tmp/workload 350
```

```
cprof 0.1.0 — sampling CPU profile
Program:   /tmp/workload
Duration:  0.852 s   Samples: 107   Interval: 5 ms (200 Hz)

Functions (top 5 of 5, sorted by inclusive time):
  Function                      Incl%    Incl   Self%    Self
  ------------------------------------------------------------------
  main                          100.0%    107    0.0%     0
  mix_hash                       89.7%     96   10.3%    11
  ___cplus_checked_add_i64       79.4%     85    9.3%    10
  cplus_checked_result           70.1%     75   70.1%    75
  fib                            10.3%     11   10.3%    11

Call tree (inclusive samples):
  ___cplus_checked_add_i64 (72.9%, 78)
    main (72.9%, 78)
      mix_hash (72.9%, 78)
        ___cplus_checked_add_i64 (65.4%, 70)
          cplus_checked_result (62.6%, 67)
        cplus_checked_result (7.5%, 8)
  ...
```

```sh
# folded stacks for flamegraph.pl / speedscope / inferno
cprof run --folded /tmp/workload 350

# write a standalone SVG flame graph and a JSON summary
cprof run --flamegraph /tmp/flame.svg --json /tmp/workload 350

# profile exactly one second of a long-running program
cprof run --duration 1 --sampling 2ms --tree /tmp/workload 5000

# keep the raw offset samples for inspection
cprof run --keep-samples /tmp/samples.txt --top 5 /tmp/workload 100
```

## Build

macOS (arm64) and Linux (x86_64/aarch64):

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
bash apps/cprof/build.sh            # release -> bin/cprof, bin/libcprof_agent.dylib, dist/
bash apps/cprof/build.sh --debug    # debug build
```

On macOS `build.sh` also compiles `src/cprof_agent.cp` into
`libcprof_agent.dylib` (Copied to `bin/` and `dist/`); the profiler looks for
it next to its own binary. On Linux only the CLI is built and sampling is not
available.

Windows: the C+ 0.4.0-alpha release includes Windows x64/arm64 compiler
archives. `apps/cprof/build.ps1` builds the CLI when `c+.exe` is on PATH;
sampling itself is macOS-only (WSL2 runs the Linux build). 

Builds through the repo integration scripts:

```sh
scripts/build-all.sh cprof
scripts/test-all.sh cprof
```

## Tests

```sh
python3 -m pytest tests/cprof -q
# or
python3 -m unittest discover -s tests/cprof -v
```

The suite compiles `tests/cprof/fixtures/burn.cp` (a deterministic two-branch
CPU burn: `work_alpha` is about twice as heavy as `work_beta`) and asserts text
tables, `--top`, inclusive ordering and invariants, JSON schema and `call_tree`,
folded stacks, SVG flame graph content, `--sampling`, `--duration`,
`--keep-samples`, selftest, usage errors and the release binary. See
[`tests/cprof/README.md`](../../tests/cprof/README.md).

## Benchmarks

Measured with `python3 benchmarks/cprof/bench.py --write` on macOS arm64 with
C+ 0.4.0-alpha. Full tables in
[`benchmarks/cprof/results.md`](../../benchmarks/cprof/results.md).

| Metric | Baseline | cprof |
| --- | ---: | ---: |
| Profile a running C+ workload for 1 second (end-to-end wall time) | macOS `sample`: 4.91 s | **1.01 s** (130 samples) — **4.9x faster** |
| Sampling overhead on the workload (unprofiled 1.128 s) | — | 1.297 s (+169 ms, 15%) |
| Report format cost for a 1 s window (text / tree / JSON / folded / JSON+SVG) | — | 1.009–1.02 s (dominated by the sampling window) |

The baseline is the built-in macOS `sample` tool profiling a live 1-second
window of the same C+ workload; cprof's own overhead is the extra wall time
the injected agent and report add to an unprofiled run.

## Screenshots

![cprof text report with call tree](docs/screenshots/cprof/profile-text.png)

![cprof folded stacks and JSON output](docs/screenshots/cprof/folded-json.png)

![cprof SVG flame graph](docs/screenshots/cprof/flamegraph.png)

![cprof self test](docs/screenshots/cprof/selftest.png)
