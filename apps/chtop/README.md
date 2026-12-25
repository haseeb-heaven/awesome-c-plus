# chtop — an interactive process monitor in Modern C+

`chtop` is an htop-style process monitor written in Modern C+ 0.3.3-alpha. It
shows a live process table (PID, user, state, CPU%, MEM%, RSS, threads, CPU
time, command) with a system summary header, and adds sortable columns, a
search/filter prompt, a process tree view, a thread view, a signal menu and an
adjustable refresh delay. On macOS it reads libproc (`proc_listallpids`,
`proc_pidinfo`) and Mach host statistics; on Linux it reads `/proc`. The same
binary also runs non-interactively (`--snapshot`, `--json`, `--threads`,
`--send-signal`) for scripts and tests.

![chtop live snapshot](../../docs/screenshots/chtop/chtop-main.png)

## Why C+

Reading a few hundred process records every second and redrawing a 120×40
character grid is a tight, allocation-sensitive loop over OS structures and
formatted buffers. C+ keeps direct access to libproc / `/proc` and the
terminal while adding RAII terminal guards (`TermGuard` with `drop()`),
deterministic ownership for the scan state, bounds-checked arrays for the
process and thread tables, and nullability markers on optional pointers.

## Features

- **Live process list** — CPU% (delta of CPU time between scans), RSS, virtual
  size, memory %, thread count, state (running/sleeping/stopped/zombie/idle),
  user, PID, PPID and accumulated CPU time.
- **Header summary** — load average (1/5/15), overall CPU%, core count, memory
  used/total, uptime, task/thread/running/zombie counts, current sort key and
  delay (or `[PAUSED]`), active filter.
- **Sorting** — `s` opens the sort menu (`1` cpu, `2` mem, `3` pid,
  `4` threads, `5` name, `6` user, `7` state, `8` time; `r` reverses).
  The active column shows an arrow (`▼`/`▲`) in the header.
- **Process tree** — `t` toggles a parent-before-children view sorted by PID
  with depth indentation; the `--tree` flag does the same for snapshots.
- **Search / filter** — `f` opens a prompt; matches command, user name or PID
  (case-insensitive substring). `c` clears the filter. `--filter TEXT` and
  `--user USER` do the same non-interactively.
- **Signal menu / kill** — `k` opens a signal menu (SIGTERM, SIGKILL, SIGHUP,
  SIGINT, SIGSTOP, SIGCONT) with a confirmation step; `--send-signal SIG PID`
  is the scriptable equivalent. Errors (unknown signal, missing pid, EPERM)
  are reported in the status message / stderr.
- **Thread view** — `T` lists the threads of the selected process (TID, state,
  CPU%, time, name) and `T` again returns; `--threads PID` prints the same
  table (or JSON) non-interactively.
- **Refresh delay** — `+` / `-` change it between 0.1 s and 10 s (also
  `--delay SEC`); `Space` pauses updates.
- **Navigation** — arrow keys, `j`, PgUp/PgDn, Home/End (`g`/`G`), wheel-free
  keyboard only.
- **Overlays** — help screen (`h`/`?`), sort menu, signal menu + confirmation,
  filter prompt, transient status messages.
- **Non-interactive modes** — `--snapshot [--width W --height H] [--limit N]`,
  `--frames N` (live multi-frame capture), `--json`, `--threads PID`,
  `--send-signal SIG PID`, `--selftest` (42 unit checks), `--bench`.
- **Backends** — macOS: libproc + `host_statistics64` / `host_statistics` /
  `getloadavg` / `sysctl`; Linux: `/proc/<pid>/{stat,status,comm,task/*}`,
  `/proc/stat`, `/proc/meminfo`, `/proc/loadavg`, `/proc/uptime`.

## Build

Requirements: the C+ compiler (`c+` 0.3.3-alpha) on `PATH` or at
`~/.capy/work/cplus-sdk/bin/c+`.

```sh
./build.sh            # → bin/chtop and dist/chtop-macos-arm64
./build.sh --debug    # unoptimised build
./run.sh              # interactive monitor
```

| Platform | Status |
| --- | --- |
| macOS arm64 | ✅ built and tested (`dist/chtop-macos-arm64`) |
| Linux x86_64 | ✅ `/proc` backend implemented and its parsers covered by `--selftest`; not run on a Linux host in this workspace |
| Windows | ❌ not supported — `build.ps1` exits with an explanation (no Toolhelp32 backend) |

## Usage

```sh
chtop                                  # interactive monitor
chtop -d 0.5 -s mem -u "$USER"         # 0.5 s delay, sort by memory, own user
chtop --snapshot --width 110 --height 30 --limit 20
chtop --snapshot --tree --filter sleep
chtop --json --sort cpu --limit 10     # machine-readable snapshot
chtop --threads 1234                   # threads of one process
chtop --send-signal TERM 1234          # send a signal
chtop --selftest                       # 42 built-in unit checks
```

Interactive keys:

| Key | Action |
| --- | --- |
| Up/Down, `j`, PgUp/PgDn, Home/End, `g`/`G` | move selection / page / jump |
| `s` | sort menu (then `1`–`8` or `r`, Esc closes) |
| `t` | toggle process tree view |
| `f` | filter prompt (Enter applies, Esc cancels) |
| `c` | clear the filter |
| `k` | signal menu, then `1`–`6` and `y` to confirm |
| `T` | thread view of the selected process (toggle) |
| `+` / `-` | faster / slower refresh delay |
| `Space` | pause / resume updates |
| `h` / `?` | help overlay |
| `q` / Ctrl-C | quit |

## Tests

```sh
python3 -m unittest tests/chtop/test_chtop.py -v     # 18 end-to-end tests
python3 -m unittest tests/chtop/test_chtop.py        # or: scripts/test-all.sh chtop
./bin/chtop --selftest                               # 42 unit checks
```

The suite covers the snapshot/JSON schema, sorting, filtering, tree and thread
views, signals (including negative paths), multi-frame capture, and the
interactive TUI driven through a real pseudo-terminal — details in
[tests/chtop/README.md](../../tests/chtop/README.md).

## Benchmark

Measured on this machine with `python3 benchmarks/chtop/bench.py --write`; full
table and method in [benchmarks/chtop/results.md](../../benchmarks/chtop/results.md).

| Metric | Measured | Baseline |
| --- | --- | --- |
| Full process scan (97 processes, 190 threads) | 0.79 ms | — |
| Visible list build (filter + sort) | 0.10 ms | — |
| Frame render, 120×40 | 1,178 fps | — |
| Thread list scan (8 threads) | 0.021 ms | — |
| `chtop --snapshot` (120×40, end to end) | 11.96 ms | `ps -axo` 60.14 ms (slower than chtop's snapshot) |
| `chtop --json` (end to end) | 54.05 ms | `top -l 1` 568.49 ms (slower) |


## Compatibility matrix

| Feature | htop | chtop | Notes |
| --- | --- | --- | --- |
| live process list, CPU%, RSS, threads | ✅ | ✅ | CPU% is the delta between two scans (first scan shows 0.0) |
| sortable columns | ✅ | ✅ | 8 sort keys via menu or `--sort` |
| header summary (load, CPU, memory, uptime, tasks) | ✅ | ✅ | |
| search / filter / user filter | ✅ | ✅ | substring match on command, user or pid |
| process tree view | ✅ | ✅ | flat pid-ordered tree; no collapse/expand |
| signal menu with confirmation | ✅ | ✅ | 6 signals in the menu; any signal by name/number via CLI |
| thread view | ✅ | ✅ | macOS thread names; Linux `task/*/comm` |
| adjustable update delay / pause | ✅ | ✅ | 0.1–10 s |
| non-interactive snapshot / JSON | ✅ (`-b`) | ✅ | `--snapshot`, `--frames`, `--json` |
| start / kill *processes* | ✅ | ❌ | can only send signals to existing processes |
| per-core CPU meters, CPU/memory/network graphs | ✅ | ❌ | header shows aggregate CPU% and memory only |
| mouse support, column reordering, setup files | ✅ | ❌ | keyboard only, fixed columns |
| macOS process state detail | htop uses task info carefully | ⚠️ | on this macOS 26 host libproc reports `pbi_status = 2` (SRUN) for every process, so the STATE column reads "running" for all of them; Linux `/proc` state is accurate |
| Linux backend | ✅ | ✅ implemented | parsers unit-tested on macOS; not executed on a Linux host here |
| Windows | ⚠️ (some builds) | ❌ | not implemented |

## Screenshots

![chtop: live snapshot](../../docs/screenshots/chtop/chtop-main.png)

![chtop: process tree view](../../docs/screenshots/chtop/chtop-tree.png)

![chtop: thread view](../../docs/screenshots/chtop/chtop-threads.png)
