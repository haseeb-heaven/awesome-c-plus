# sysmon — Real-Time Terminal UI System Monitor in Modern C+ (port of Goose sysmon)

sysmon is a Modern C+ port of [awesome-goose sysmon](https://github.com/haseeb-heaven/awesome-goose/blob/main/src/console/sysmon/sysmon.goose) (Goose, MIT): a full-screen TrueColor terminal system monitor with live CPU, memory, disk and process telemetry.

![sysmon screen](../../docs/screenshots/sysmon/live.png)

## Features

- **Live CPU panel** — aggregate usage with User/Sys breakdown, a Unicode sparkline history graph, and per-core mini bars (2 or 3 columns adaptively).
- **Memory & Swap panel** — Activity-Monitor-accurate RAM breakdown (App, Wired, Compressed, Cached, Free) plus Swap usage.
- **Storage & Disks panel** — mounted volumes with usage bars, used/total capacity and free space (macOS volume space-used aware).
- **Top Processes table** — PID, name, memory, memory %, threads, CPU time; sortable by Memory, CPU Time or PID; scrollable with the keyboard.
- **Two themes** — Cyber Dark and Nord, 24-bit TrueColor, zero-flicker cell-diff rendering.
- **Interactive keys** — `Q` quit, `R` refresh, `P`/Space pause, `M`/`C`/`I` sort by MEM/CPU/PID, `T` theme, `+`/`-` refresh rate (0.5–3 s), Up/Down/Home/End/PgUp/PgDn navigate, Esc/Ctrl-C quit.
- **Non-interactive modes** — `--once` prints a plain summary, `--ansi-dump` renders one 96×28 TrueColor frame (used for screenshots), `--test` runs self tests.

## Why C+

The macOS telemetry probe uses the same Mach / sysctl / libproc / statvfs calls as the Goose C probe (the `SystemProbe` class in `src/sysmon.cp`, with a Linux `/proc` implementation for portability), and the TUI layer reimplements the goose-tui widgets (panels, sparkline, table columns, list scrolling, status bar) in Modern C+ classes (`Theme`, `Style`, `Canvas`, `AnsiOut`, `Presenter`, `SysmonView`, `MonState`, `SysmonApp`). Layout, colors, strings and formatting match the Goose original cell-for-cell; the compiled binary is 0.82x its size and `--once`/`--ansi-dump` run slightly faster.

## Build and run

```sh
bash apps/sysmon/build.sh            # macOS / Linux -> bin/sysmon, dist/sysmon-macos-arm64
apps/sysmon/bin/sysmon               # interactive full-screen monitor
apps/sysmon/bin/sysmon --once        # plain summary
apps/sysmon/bin/sysmon --ansi-dump   # one 96x28 TrueColor frame
apps/sysmon/bin/sysmon --test        # self tests
```

Windows: `build.ps1` is provided but this probe targets macOS/Linux system APIs; the Windows SDK does not ship Mach/libproc/`/proc`, so Windows is not supported by this port.

## Run in the browser (WebAssembly)

Built to `web/wasm/sysmon.wasm` by `web/build-wasm.sh` from this same source
(`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`, with
`apps/sysmon/wasm/sysmon_wasm.c` adding the frame API). A browser has no OS
kernel, `/proc` or `sysctl`, so `SystemProbe` has a `__wasm32__` probe
backend that reports a simulated 4-core `wasm-sandbox` machine whose load,
memory, disk and process numbers evolve every sample — that keeps the same
`SysmonView::draw()` / `MonState::handle_key()` TUI code rendering live. In `web/index.html`
(`?app=sysmon`) the Live TUI tab drives `cp_tui_open` / `cp_tui_frame` /
`cp_tui_key` at 1 Hz (keys: `t` theme, `m`/`c`/`i` sort, arrows select,
`p` pause, `+`/`-` rate, `r` resample); the terminal tab runs `sysmon --once`,
`--ansi-dump` (rendered from its ANSI colour + cursor addressing) and
`--test`. The simulated data is labelled as such in the page.

## Tests

```sh
python3 -m pytest tests/sysmon -q
```

`tests/sysmon/test_sysmon.py` builds the binary if needed and verifies the exact `--test` output,
`--once` summary structure and value ranges, the `--ansi-dump` grid layout (all panels, headers,
status bar, block characters, TrueColor SGR codes), a live pseudo-terminal session (theme toggle,
sort key, pause, quit, alternate screen enter/restore) and the non-TTY error path, plus an
optional differential `--test` check against the Goose original.

## Benchmark

Baseline: Goose `sysmon` v2.2.1 macOS arm64 release binary. Run
`python3 benchmarks/sysmon/bench.py`; median of 10 end-to-end process runs:

| Workload | Goose (ms) | C+ (ms) | C+ / Goose |
| --- | ---: | ---: | ---: |
| `--once` | 73.34 | 71.66 | 0.98x faster |
| `--ansi-dump` | 73.95 | 71.24 | 0.96x faster |
| `--test` | 138.58 | 138.21 | 1.00x |

| Metric | Goose | C+ | C+ / Goose |
| --- | ---: | ---: | ---: |
| Peak RSS (`--once`) | 2,015,232 KiB | 1,818,624 KiB | 0.90x |
| Binary size | 164,712 bytes | 135,352 bytes | 0.82x |

`--once` and `--test` include the 60 ms two-sample CPU tick probe by design. Full numbers:
[benchmarks/sysmon/results.md](../../benchmarks/sysmon/results.md).
