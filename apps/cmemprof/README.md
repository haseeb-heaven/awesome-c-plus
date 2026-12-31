# cmemprof — memory profiler and leak checker for C+ programs

`cmemprof` is a two-part memory profiler for native C+ programs, written in
Modern C+ (default safe mode, no `--legacy-c`):

- **`libcmemprof.dylib` / `libcmemprof.so`** — an allocation interposer built by
  C+ and loaded into an unmodified program with `DYLD_INSERT_LIBRARIES`
  (macOS) or `LD_PRELOAD` (Linux). It interposes `malloc`, `calloc`, `realloc`
  and `free`, records every allocation with its size, backtrace and
  generation, keeps a quarantine of recently freed blocks, and logs leaks,
  double frees and writes after free at exit.
- **`cmemprof`** — the C+ analyzer CLI that launches a program under the
  interposer (`cmemprof run`), replays the recorded trace (`cmemprof report`),
  resolves frames to function / file:line, and prints a text or JSON report with
  a heap timeline, peak heap usage, leak totals, violations and an SVG timeline.

C+ programs compile to ordinary Mach-O / ELF binaries, so the interposer also
works on C-compiled test fixtures and any other native binary.

![cmemprof leaks report](../../docs/screenshots/cmemprof/leaks-report.png)

![cmemprof double free and use-after-free report](../../docs/screenshots/cmemprof/violations.png)

![cmemprof SVG heap timeline](../../docs/screenshots/cmemprof/timeline.png)

## Why C+

A memory profiler is a systems program: a tiny, allocation-free hot path (hash
table bookkeeping, backtrace capture, buffered writes), a fixed binary trace
format and a streaming analyzer over millions of events. C+ keeps the direct
control over memory layout and syscalls that this needs — the interposer talks
to the OS through `mmap`, `write` and `backtrace()` and resolves the real
allocator through `malloc_zone_*` / `__libc_*` — while the default safe mode
catches null dereferences and unsafe operations in the analyzer. Both the
interposer and the CLI are compiled by `c+ 0.4.0-alpha` from `.cp` sources with
no C++ runtime and no third-party libraries.

## Features

- **`run`** — forks, sets `DYLD_INSERT_LIBRARIES` / `LD_PRELOAD`, runs the
  target with its arguments, waits for it, then analyzes the trace and returns
  the program's exit status (`128 + signal` if it was killed).
- **`report`** — analyzes a saved trace (`--trace-out FILE --keep-trace`).
- **Leak detection at exit** — every block still live at exit with its byte
  total, allocation generation, pointer and stack trace; the summary reports
  allocated / freed bytes, live blocks, peak blocks and peak bytes with the
  time the peak occurred.
- **Double-free and realloc-after-free detection** — freed blocks stay in a
  quarantine (default 4,096 blocks, `--quarantine N`). A second `free` (or a
  `realloc` of a quarantined pointer) is reported as a violation with the
  original allocation stack and the stack where it was detected.
- **Use-after-free write detection** — quarantined blocks are filled with
  `0xDD`; at exit the first 64 bytes of each are scanned and modified bytes are
  reported against the allocation that owned them.
- **Heap timeline** — live bytes / blocks sampled across the run (up to ~400
  points), drawn as an SVG area chart with peak marker and violation ticks
  (`--svg FILE`), plus a compact text sparkline.
- **Top allocation sites** — call stacks aggregated by live / total bytes and
  blocks, sorted by total bytes (`--top N`).
- **Filters** — `--filter-fn PATTERN` (substring match on any stack frame),
  `--min-size` / `--max-size` (leak sizes in bytes), `--leaks-only`,
  `--include-external` (show allocations whose stack lies outside the main
  executable, hidden by default).
- **Output formats** — text, JSON (`--format json`; program stdout is routed
  to stderr so stdout stays valid JSON) and SVG (`--svg FILE`). `--output FILE`
  writes the report to a file. `--fail-on-leak` returns exit code 1 when a
  leak or violation is reported (CI gate).
- **`--backtrace-depth N`** — frames per event, 0..16, default 6; 0 disables
  stack capture for maximum speed.
- **`--selftest`** — 32 built-in checks over synthetic traces and all report
  writers.
- **Portable interposer** — macOS uses `__DATA,__interpose` records; Linux
  uses exported `malloc`/`calloc`/`realloc`/`free` symbols with `LD_PRELOAD`.

## Compatibility matrix

| Area | valgrind memcheck | AddressSanitizer / LeakSanitizer | cmemprof | Notes / gap |
| --- | --- | --- | --- | --- |
| Leak detection with stacks | ✅ | ✅ | ✅ | at exit, with byte totals and resolved stacks |
| Double free | ✅ | ✅ | ✅ | while the pointer is still in the quarantine (default 4,096 blocks) |
| Use-after-free writes | ✅ | ✅ | ✅ (partial) | pattern scan of the first 64 bytes of quarantined blocks at exit |
| Use-after-free reads | ✅ | ✅ | ❌ | quarantine + pattern fill cannot detect reads |
| Heap buffer overflow / underflow | ✅ | ✅ | ❌ | no red zones / shadow memory |
| Invalid free of a never-allocated pointer | ✅ | ✅ | ⚠️ | logged as an untracked free and passed through to the real allocator |
| Heap timeline / peak | ➖ | ➖ | ✅ | SVG area chart + text sparkline + JSON samples |
| Allocation site aggregation | ✅ | ✅ | ✅ | top sites sorted by total bytes |
| JSON / SVG / text output | text / XML | text | ✅ | `--format json`, `--svg FILE`, text |
| Function / size filters | ✅ | ➖ | ✅ | `--filter-fn`, `--min-size`, `--max-size`, `--leaks-only` |
| Build-time integration required | no | yes (compile + link flags) | no | `DYLD_INSERT_LIBRARIES` / `LD_PRELOAD` on unmodified binaries |
| `realloc` / `calloc` tracking | ✅ | ✅ | ✅ | realloc is logged as one event and replayed as free + alloc |
| Aligned allocations (`posix_memalign`, `aligned_alloc`, `valloc`) | ✅ | ✅ | ❌ | only `malloc`, `calloc`, `realloc`, `free` are interposed |
| Threads | ✅ | ✅ | ⚠️ | hooks are serialized; allocations made re-entrantly (inside the hook itself) bypass recording |
| Multi-process / fork | ✅ | partial | ❌ | one trace per process; the CLI profiles the direct child only |
| ORIGIN / allocation ordering timeline in a debugger | ✅ | partial | ❌ | out of scope |
| Platforms | Linux/macOS | Linux/macOS/Windows | macOS arm64 tested; Linux source-ready; Windows report only | Linux uses `LD_PRELOAD` + `__libc_*` + `addr2line` (not exercised in this repo's run); `build.ps1` builds the analyzer only |

## How it works

1. `cmemprof run` finds `libcmemprof.dylib` next to itself (or uses
   `CMEMPROF_LIB`), creates a trace file and `fork`/`exec`s the target with
   `DYLD_INSERT_LIBRARIES` (macOS) or `LD_PRELOAD` (Linux), passing settings
   through `CMEMPROF_*` environment variables.
2. The interposer's constructor opens the trace and writes a 512-byte header
   (magic `CMEMPROF`, version, record size, main image base / size, program
   path). Before the constructor runs (early libSystem/objc allocations), hooks
   pass through to `malloc_zone_*` without recording; once initialised, every
   `malloc` / `calloc` / `realloc` / `free` is logged as a fixed 184-byte event.
3. Each allocation gets a monotonically increasing **generation** id. Active
   allocations live in an `mmap`-backed open-addressing hash table
   (pointer → size, generation, state); freed blocks are moved to the
   quarantine ring and stay in the table as `quarantined`.
4. On `free` of a quarantined pointer the interposer logs a **double-free**
   violation instead of calling the allocator. Quarantined blocks are filled
   with `0xDD`; evicted blocks (ring full) are actually freed.
5. The destructor scans the quarantine for modified bytes (**use-after-free
   write**), emits a `LEAK` event for each surviving allocation, then an `EXIT`
   summary, flushes the trace and closes it.
6. The C+ analyzer replays events to compute totals, live/peak heap and
   per-stack allocation sites, does a second pass to attach allocation stacks
   to leaks and violations by generation, and resolves main-executable frames
   with `atos` on macOS (batched in one call) or `addr2line` on Linux, falling
   back to raw addresses.

### Trace format

| Part | Contents |
| --- | --- |
| Header (512 bytes) | `magic[8]` = `CMEMPROF`, `version` = 1, `header_size`, `record_size` = 184, `image_base`, `image_size`, `start_ns`, `pid`, `pointer_size`, `flags`, `program[256]`, `args[184]` |
| Event (184 bytes) | `kind` (1 alloc, 2 calloc, 3 free, 4 realloc, 5 violation, 6 exit, 7 leak, 8 untracked free), `depth`, `seq` (violation subtype for kind 5), `gen`, `ptr`, `size`, `new_ptr`, `time_ns`, `frames[16]` |

The analyzer validates magic, version, header size and record size, and reports
a clear error (exit 2) for truncated or foreign files.

## Build

```sh
# macOS / Linux — needs c+ 0.4.0-alpha on PATH or at ~/.capy/work/cplus-sdk-0.4.0/bin/c+
./build.sh            # bin/cmemprof + bin/libcmemprof.{dylib,so}
                      # dist/cmemprof/cmemprof-macos-arm64 + dist/cmemprof/libcmemprof

# Windows (PowerShell): analyzer only — the interposer is POSIX (macOS/Linux)
powershell -File build.ps1
```

Both artifacts are built with `--release --default --no-werror --sanitize=none`
(the default safe mode stays on; only the Homebrew UBSan runtime dependency is
dropped so the binaries are self-contained). The release CLI reads the
interposer from the directory containing the executable, so keep
`cmemprof-macos-arm64` and `libcmemprof` together (or set `CMEMPROF_LIB`).

## Run

```sh
# compile any program (a C+ program or any native binary) and profile it
cmemprof run -- ./myprogram arg1 arg2

# a clean run vs a leaking run
cmemprof run -- ./myprogram clean
cmemprof run -- ./myprogram leaks

# keep the raw trace, then analyze it separately
cmemprof run --trace-out run.trace --keep-trace -- ./myprogram
cmemprof report run.trace --format json --output report.json

# SVG heap timeline + leak gate for CI
cmemprof run --svg timeline.svg --fail-on-leak -- ./myprogram
```

### CLI

```sh
cmemprof run [options] -- <program> [args...]
cmemprof report <trace> [options]
cmemprof --selftest
cmemprof --version | --help
```

Reporting options: `--format text|json`, `--leaks-only`, `--include-external`,
`--filter-fn PATTERN`, `--min-size BYTES`, `--max-size BYTES`, `--top N`,
`--svg FILE`, `--output FILE`, `--no-symbols`, `--program PATH`,
`--fail-on-leak`.

Run options: `--backtrace-depth N` (0..16, default 6), `--quarantine N`
(default 4096, 0 disables), `--trace-out FILE`, `--keep-trace`.

### Example output

```text
$ cmemprof run -- ./fixture leaks
cmemprof 1.0.0 — memory report
program    ./fixture
trace      /tmp/cmemprof-17326.trace (9 events, 3.63 ms)
heap
  allocations    4 (5,284 B)
  frees          0 (0 B)
  live at end    4 blocks, 5,284 B
  peak           4 blocks, 5,284 B at 0.139 ms
  quarantine     4,096 slots, 0 evicted
leaks      3 blocks, 1,188 B
  #1  1024 B  gen #3  ptr 0x100d7dca0
      #0  leak_a  fixture.c:17
      #1  main  fixture.c:71
      #2  0x18cb08d7c  [external]
  #2  100 B  gen #1  ptr 0x100d7d6e0
      #0  leak_a  fixture.c:17
      #1  main  fixture.c:69
  #3  64 B  gen #2  ptr 0x100d7d750
      #0  leak_b  fixture.c:24
      #1  main  fixture.c:70
violations 0
  (none)
top allocation sites (by total bytes)
  1,024 B  1 blocks  leak_a  fixture.c:17
  ...
```

A double free and a write-after-free look like this:

```text
violations 2
  #1  double-free  64 B  gen #4  ptr 0x10088d9b0  at 0.330 ms
      allocated by:
        #0  double_free_case  fixture.c:28
        #1  main  fixture.c:76
      detected at:
        #0  double_free_case  fixture.c:28
        #1  main  fixture.c:76
  #2  use-after-free (write after free)  48 B  gen #5  ptr 0x10088deb0  at 0.360 ms
      1 byte(s) of the freed block were overwritten
      allocated by:
        #0  use_after_free_case  fixture.c:34
        #1  main  fixture.c:83
```

### JSON shape

```json
{
  "tool": "cmemprof", "version": "1.0.0",
  "trace": "...", "program": "...", "events": 9, "duration_ms": 3.6, "exited": true,
  "summary": {"allocations": 4, "frees": 0, "alloc_bytes": 5284, "freed_bytes": 0,
              "live_blocks": 4, "live_bytes": 5284, "peak_blocks": 4, "peak_bytes": 5284,
              "peak_ms": 0.139, "unknown_frees": 0, "quarantine_limit": 4096,
              "quarantine_evicted": 0},
  "leaks": [{"ptr": "0x...", "size": 1024, "gen": 3, "stack": ["leak_a  fixture.c:17", "..."]}],
  "violations": [{"kind": "double-free", "ptr": "0x...", "size": 64, "gen": 4,
                  "bad_bytes": 0, "stack": ["..."], "alloc_stack": ["..."]}],
  "top_sites": [{"function": "leak_a  fixture.c:17", "bytes": 0, "blocks": 0,
                 "alloc_bytes": 1024, "alloc_blocks": 1, "stack": ["..."]}],
  "timeline": [{"t_ms": 0.0, "live_bytes": 0, "live_blocks": 0}],
  "excluded_external": {"blocks": 1, "bytes": 4096},
  "shown_leaks": {"blocks": 3, "bytes": 1188},
  "filters": {"leaks_only": false, "include_external": false, "min_size": null,
              "max_size": null, "filter_fn": null}
}
```

## Tests

```sh
python3 -m unittest tests/cmemprof/test_cmemprof.py -v
```

The 24 end-to-end tests compile `tests/cmemprof/fixtures/fixture.c` with the
system C compiler (`clang`/`gcc`) and exercise clean, leaking, double-free,
use-after-free, realloc and exit-code fixtures, filters, backtrace depths,
quarantine sizes, external-stack classification, JSON/SVG/text output, saved
traces, the `--fail-on-leak` gate and negative paths. See
[tests/cmemprof/README.md](../../tests/cmemprof/README.md).

`cmemprof --selftest` runs 32 built-in checks on synthetic traces (no compiler
or external tools needed).

## Benchmark

Measured on this Apple Silicon MacBook Pro (arm64, macOS), C+ 0.4.0-alpha
release build, median of 5 runs; full method and samples in
[benchmarks/cmemprof/results.md](../../benchmarks/cmemprof/results.md).
Reproduce with `python3 benchmarks/cmemprof/bench.py --write`.

Workload: `benchmarks/cmemprof/heavy.c`, 150,000 malloc/realloc/free iterations
(303,001 trace events, 53.2 MiB trace).

| Configuration | Median (s) | Overhead vs native |
| --- | ---: | ---: |
| Native (no interposer) | 0.0093 | 1.0x |
| Interposer only, `CMEMPROF_DEPTH=0`, trace discarded | 0.0493 | 5.3x slower |
| `cmemprof run --backtrace-depth 0` (writes trace + reports) | 0.2716 | 29.3x slower |
| `cmemprof run --backtrace-depth 6` (stacks + reports) | 0.2953 | 31.8x slower |

Analysis throughput on the same 303k-event trace:

| Implementation | Median (s) | Speed |
| --- | ---: | --- |
| Python reference analyzer | 0.1773 | 1.0x |
| **cmemprof (C+ analyzer)** | **0.0277** | **6.4x faster** |

The headline row in the root README benchmark table is the analyzer
comparison: **C+ faster 6.4x**. Interposer overhead is the expected cost of
logging every allocation; `--backtrace-depth 0` and `--quarantine 0` are the
knobs for large workloads.

## Limitations (honest gaps)

- **Not a full memory sanitizer.** There are no red zones or shadow memory, so
  heap overflows, underflows and reads from freed memory are not detected.
  Use-after-free detection covers writes to the first 64 bytes of blocks still
  held in the quarantine ring (4,096 blocks by default; older blocks are evicted
  and actually freed).
- **Quarantine-limited double-free detection.** A double free is caught while
  the pointer is in the quarantine; once evicted, a second free is passed to
  the real allocator and may crash or corrupt the heap.
- **Only four allocator entry points** are interposed: `malloc`, `calloc`,
  `realloc`, `free`. `posix_memalign`, `aligned_alloc`, `valloc`, `mmap` and
  C++/C+ `new` operators (which lower to `malloc` in C+) are not specially
  tracked.
- **External stacks are hidden by default.** Allocations made inside libc
  (for example the stdio buffer allocated on the first `printf`) have no frame
  in the main executable and are counted in the summary but excluded from the
  leak list unless `--include-external` is passed.
- **Symbolization needs the binary.** Frames are resolved with `atos` (macOS)
  or `addr2line` (Linux) against the main executable; shared-library frames
  stay as raw addresses marked `[external]`. Pass `--no-symbols` to skip the
  symbolizer.
- **Single process, approximate threads.** Only the direct child is profiled;
  hooks are serialized, and allocations made re-entrantly inside the hook
  itself bypass recording. There is no per-thread breakdown.
- **Windows:** `build.ps1` builds the analyzer (`report`, `--selftest`), but
  the interposer is POSIX-only (macOS `__DATA,__interpose` / Linux
  `LD_PRELOAD`), so `cmemprof run` is unsupported there.
- **Linux path source-ready, macOS tested.** The `LD_PRELOAD` + `__libc_*` +
  `addr2line` code is implemented under `#else` branches, but this repository's
  run and benchmarks were executed on macOS arm64 only.

## Files

```
apps/cmemprof/
  build.sh, build.ps1, run.sh
  src/cmemprof.cp      CLI: run / report / selftest, option parsing, child launcher
  (analyzer classes live in src/cmemprof.cp: trace reader, replay, stacks, symbolization, text/JSON/SVG)
  src/libcmemprof.cp   allocation interposer (built as a shared library)
  dist/cmemprof/cmemprof-macos-arm64 + libcmemprof (the interposer)
tests/cmemprof/        end-to-end tests + C fixtures
benchmarks/cmemprof/   heavy.c workload, bench.py, results.md
docs/screenshots/cmemprof/  terminal and SVG screenshots
```
