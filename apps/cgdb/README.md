# cgdb — a terminal debugger frontend in C+

`cgdb` is a full-screen terminal debugger frontend written in **Modern C+**
0.3.3-alpha (default safe mode, `.cp` + `.hp`, C+ stdlib). It plays the role
cgdb plays for GDB: a source window with breakpoints and the current line, a
side pane for locals / stack / registers / memory / breakpoints / disassembly,
a gdb-flavoured command prompt and console — while the actual debugging is
done by **LLDB** through its Python API.

Everything in the frontend (CLI, command language, JSON protocol, pane
rendering, key handling, snapshot mode) is C+. A small embedded Python bridge
(`src/lldb_bridge.py`, compiled into the binary at build time) runs inside
`lldb -b` and speaks newline-delimited JSON with the C+ frontend over two
private named pipes.

![cgdb debugging a C fixture: source window, locals pane and observed breakpoints](../../docs/screenshots/cgdb/tui-local.png)

![cgdb registers pane while stopped in add()](../../docs/screenshots/cgdb/tui-registers.png)

## Why C+

A debugger frontend is a tight loop of terminal I/O, string formatting, layout
arithmetic and process plumbing — C's home turf. C+ adds what a long-running
interactive tool needs: deterministic RAII cleanup of the terminal/backend
resources, bounds-checked string building (`SB`) and JSON handling that never
silently reads past a buffer, and a real build/check pipeline without
sacrificing a standalone native binary. It also gives us a chance to validate
that a non-trivial POSIX TUI + subprocess protocol is practical in C+ today:
the compiler enforced nullable-pointer and allocator rules on the way, and the
release binary is ~170 KB with no runtime dependencies beyond libc and LLDB.

## Features

- **Real debugging through LLDB** — breakpoints by function, `file:line` or
  address; one-shot breakpoints; run/restart with program arguments; `next`
  (step over), `step` (step into), `finish` (step out), `continue`, `kill`.
- **Inspection** — locals and arguments, `print`/`set` expression evaluation,
  call stack with frame selection, CPU registers (all register sets, including
  FP/NEON), `register <name>`, memory dumps by address or `&variable`
  (`bytes|words|qwords`), disassembly by function or current frame, thread list.
- **Frontend source view** — the current file is read and cached by the
  frontend, with the current line highlighted, breakpoint markers, scrolling
  and a `list [file:line] [count]` command.
- **Full-screen TUI** — source window + switchable side pane (locals, stack,
  registers, memory, breakpoints, disassembly, help) + console + prompt,
  alternate screen, raw termios mode, resize handling; verified in a real
  pseudo-terminal by the test suite.
- **Batch and JSON modes** — `--batch` executes `-ex` commands (or
  `--command-file`), `--json` emits one structured JSON object per command for
  tooling and tests.
- **Non-interactive UI snapshot** — `--dump-ui --size WxH --ui-pane ...`
  renders one real TUI frame with ANSI escapes (used for tests and for the
  screenshots above).
- **`--help`, `--version`, `--selftest`** — the selftest runs unit checks
  (JSON parser/serializer, text clipping, hexdump, argument splitting) and,
  when a C compiler is present, a live LLDB round trip: compile a fixture,
  break, inspect, step, read memory and registers, continue, and check the
  captured program output. When it cannot run, the selftest says so in its
  output instead of failing.

## Build

Requirements: C+ 0.3.3-alpha, LLDB with its embedded Python (the system LLDB
that ships with macOS and most Linux distros has it), Python 3 (only for the
build step that embeds the bridge script), and a C compiler for the tests and
the selftest.

```sh
# macOS / Linux
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
cd apps/cgdb
./build.sh                      # release build → bin/cgdb + dist/cgdb-macos-arm64
./build.sh --debug              # debug build
./bin/cgdb --version
./bin/cgdb --selftest
```

`build.sh` honours `$CPLUS` (default `c+` or the SDK path above) and prints the
binary path as its last line, so the repository-level
`scripts/build-all.sh` picks it up automatically.

| Platform | Status |
| --- | --- |
| macOS arm64 | ✅ built, tested, release binary in `dist/cgdb-macos-arm64` |
| Linux x86_64 | ✅ source is POSIX-only (`mkfifo`, `poll`, `termios`); build with `./build.sh`, requires LLDB's Python bindings |
| Windows | ❌ not supported: LLDB for Windows has no embedded Python bridge and the frontend needs POSIX named pipes/termios; `build.ps1` explains this and exits non-zero. Use WSL2. |

The release binary is standalone: the LLDB bridge script is embedded in the
executable and written to a private temp directory at run time.

## Run

```sh
# Interactive TUI on a program (opens on main(), then r runs it)
./bin/cgdb ./fixture

# Start at a breakpoint (like gdb -ex ...)
./bin/cgdb -ex 'break add' -ex run ./fixture

# Batch: break, inspect, step, inspect registers/memory, continue
./bin/cgdb --batch -ex 'break add' -ex run -ex locals -ex 'print a + b' \
    -ex next -ex registers -ex 'memory &x 8' -ex 'disassemble add' \
    -ex backtrace -ex continue ./fixture

# Same, machine-readable
./bin/cgdb --batch --json -ex 'break add' -ex run -ex locals ./fixture

# Commands from a file (one per line, '#' comments)
./bin/cgdb --batch --command-file commands.txt ./fixture arg1 arg2

# One rendered TUI frame, non-interactive (tests, docs, screenshots)
./bin/cgdb --dump-ui --size 100x28 --ui-pane registers \
    -ex 'break add' -ex run ./fixture
```

`run.sh` builds on first use and forwards its arguments.

### Options

| Option | Meaning |
| --- | --- |
| `-h`, `--help` | usage text |
| `-V`, `--version` | version and backend line |
| `-b`, `--batch` | run `-ex` commands and exit (implied when stdout/stdin is not a TTY) |
| `-j`, `--json` | one JSON object per command (batch) |
| `-e CMD`, `--ex CMD`, `-ex CMD` | execute `CMD` before the TUI / during batch (repeatable) |
| `-x FILE`, `--command-file FILE` | execute commands from FILE |
| `--dump-ui` | print one rendered TUI frame and exit |
| `--size WxH` | frame size for `--dump-ui` (default 100x30, min 40x14) |
| `--ui-pane NAME` | side pane: `locals`, `stack`, `registers`, `memory`, `breakpoints`, `disassembly`, `help` |
| `--timeout MS` | per-command backend timeout (default 120000 ms) |
| `--lldb PATH` | LLDB executable to drive (default `lldb` on `PATH`) |
| `--selftest` | run unit + live checks and exit |

### Command language

The same commands work in batch `-ex`, command files and the TUI `:` prompt.

| Command | Aliases | What it does |
| --- | --- | --- |
| `break <func\|file:line\|*addr>` | `b` | set a breakpoint |
| `tbreak <spec>` | | one-shot breakpoint |
| `delete <id>` / `delete all` | `d` | remove breakpoint(s) |
| `enable <id>` / `disable <id>` | | toggle a breakpoint |
| `breakpoints` | `info breakpoints` | list breakpoints with hit counts |
| `run [args...]` | `r` | start or restart the program |
| `continue` | `c` | resume until the next stop |
| `next` | `n` | step over |
| `step` | `s` | step into |
| `finish` | `fin` | step out of the current frame |
| `kill` | | kill the process |
| `locals` / `args` | `info locals`, `info args` | list variables / arguments |
| `print <expr>` | `p` | evaluate an expression |
| `set <var> = <expr>` | | assign to a variable |
| `backtrace` | `bt` | call stack (`>` marks the selected frame) |
| `frame <n>` | `f` | select a stack frame |
| `registers` | `reg`, `info registers` | dump every register |
| `register <name>` | | read one register |
| `memory <addr\|&var> [count] [bytes\|words\|qwords]` | `x` | hex dump memory |
| `disassemble [func]` | `disas` | show instructions |
| `threads` | `info threads` | list threads |
| `list [file:line\|line] [count]` | `source` | show source around a line |
| `status` | | program, stop state, breakpoints, threads |
| `help` | `?` | command summary |
| `quit` | `q`, `exit` | leave cgdb |

A command that cannot run (stepping before `run`, a bad expression, an
invalid breakpoint id, an unreadable address, an unknown command) reports
`error: ...` and makes the batch process exit non-zero; the tests assert each
of these paths.

### TUI keys

| Key | Action |
| --- | --- |
| `s` / `n` / `f` / `c` / `r` | step, next, finish, continue, run |
| `b` | toggle a breakpoint on the cursor line |
| `B` | clear all breakpoints |
| `j`/`k`, arrows, PgUp/PgDn, `g`/`G` | scroll the source window |
| `1`–`6`, `Tab` | locals, stack, registers, memory, breakpoints, disassembly |
| `:` | command prompt (Enter runs, Esc cancels) |
| `?` | help pane |
| `q` / `Ctrl-C` | quit |

## Architecture

```mermaid
sequenceDiagram
    participant U as Terminal / batch
    participant F as cgdb (C+ frontend)
    participant B as lldb_bridge.py (inside lldb -b)
    participant L as LLDB / debuggee
    U->>F: keys, -ex commands
    F->>B: JSON command over in.pipe
    B->>L: SB API (breakpoints, stepping, variables...)
    L-->>B: stop state, values, memory
    B-->>F: JSON response over out.pipe (2 KiB chunks)
    F->>U: rendered panes / text / JSON
```

- **Transport** — the frontend creates a private temp dir, two FIFOs and the
  program-output capture file, then starts `lldb -b -o "script exec(open(...))"`
  with `CGDB_PIPE_IN`, `CGDB_PIPE_OUT` and `CGDB_OUT_FILE` in its environment.
  lldb's own stdout goes to a log file, and the debuggee's stdout/stderr are
  reopened onto the capture file with `AddOpenFileAction`, so program output is
  shown by the frontend without mixing into the protocol.
- **Protocol** — one JSON object per line in each direction, IDs echoed back.
  Responses are written in 2 KiB chunks: macOS FIFOs stall a single >16 KiB
  write without waking a `poll()`ing reader, which is noted in the bridge
  source. The frontend ignores unexpected descriptors in lldb by closing its
  pipes in the child before exec.
- **Frontend modules** — `src/cjson.hp` (JSON reader/writer + `SB` string
  buffer), `src/backend.hp` (process + FIFO transport), `src/cgdb.cp` (CLI,
  command dispatcher, TUI, batch, selftest), `src/lldb_bridge.py` (backend).
- **Memory ownership** — all allocations go through the checked C+ stdlib
  allocator (`stdlib_alloc`/`stdlib_realloc`/`stdlib_release`) or the CTL-style
  `SB` buffer; parsed JSON trees are owned and released in one place per
  command result. Nullable pointers are annotated with `CPLUS_NULLABLE` and
  the compiler enforces the distinction.

## Compatibility matrix

cgdb backend = LLDB Python API on macOS arm64. The table states what is
covered, what is partial, and what is missing, compared with the original
cgdb (a GDB frontend) and the classic GDB command set.

| Capability | cgdb (this project) | Notes |
| --- | --- | --- |
| Source window with current line + breakpoint markers | ✅ | read by the frontend from disk, cached per file |
| Breakpoints: function / `file:line` / `*address` | ✅ | LLDB resolves to the first statement line of the function (prologue skipping) |
| One-shot breakpoints (`tbreak`) | ✅ | |
| Breakpoint list, enable/disable, delete, delete all, hit counts | ✅ | |
| Conditional breakpoints / ignore counts | ❌ | not implemented; LLDB supports it via the Python API but no command is exposed |
| Breakpoint watchpoints (`watch`/`rwatch`) | ❌ | not implemented |
| `next` / `step` / `finish` / `continue` | ✅ | |
| Reverse debugging | ❌ | not implemented |
| Locals and arguments | ✅ | current frame only |
| Expression evaluation (`print`, `set`) | ✅ | LLDB's C/C++ expression evaluator; language/ABI rules of the debuggee apply |
| Call stack + frame selection | ✅ | frame selection affects locals/registers/memory/disassembly |
| Register view (GPR, FP/NEON sets) | ✅ | one register or all |
| Memory view | ✅ | `bytes`, `words`, `qwords`, 1–4096 bytes per read; no writing memory |
| Disassembly | ✅ | whole function, 48 instructions by default |
| Thread list | ✅ | list only — switching threads is not implemented (uses LLDB's selected thread) |
| Program arguments | ✅ | `cgdb ./prog a b` or `run a b` |
| Program stdin | ❌ | the debuggee's stdin is `/dev/null`; program output is captured and shown |
| Program output display | ✅ | captured to a file and shown in console / batch output |
| Multiple source files | ✅ | stop locations switch the source view; `list file:line` reads any file |
| TUI (alt screen, panes, prompt, help, resize) | ✅ | requires a TTY; min practical size 64×18, hard minimum 40×14 |
| Mouse support | ❌ | keyboard only |
| Batch, JSON, command file, dump-ui | ✅ | |
| Self tests | ✅ | unit + live LLDB round trip |
| GDB backend / GDB MI | ❌ | this build drives LLDB only |
| DAP (Debug Adapter Protocol) server | ❌ | JSON protocol is internal to the frontend/bridge |
| Remote debugging / `attach` to a PID | ❌ | launches the program itself |
| macOS arm64 | ✅ | tested here |
| Linux x86_64 | ⚠️ source-compatible | POSIX-only code (`mkfifo`, `poll`, `termios`); needs LLDB with Python bindings; not run in this environment |
| Windows | ❌ | unsupported (see build.ps1) |
| Debugging C++ / Swift / Rust programs | ⚠️ | not tested here; anything LLDB can debug should load, but locals/expression tests only cover C fixtures |

Known gaps are deliberate: the scope is a real, reliable source-level debugger
frontend, not a full GDB replacement. The JSON protocol would make a DAP layer
or GDB MI backend straightforward future work.

## Tests

```sh
python3 -m unittest tests/cgdb/test_cgdb.py -v
# or
python3 -m pytest tests/cgdb
# or through the repository runner
scripts/test-all.sh cgdb
```

The suite builds the C+ binary when needed, compiles two small C fixtures with
the host compiler, and covers CLI contracts, the batch/JSON workflow, negative
paths, UI snapshot frames for every pane, and a real interactive TUI session
driven through a pseudo-terminal (breakpoint via `b`, run, step twice, switch
to the registers pane, `print x` through the `:` prompt, continue, quit with
`Ctrl-C`). See [tests/cgdb/README.md](../../tests/cgdb/README.md) for the
per-test coverage list.

The binary's own `--selftest` runs 22 unit checks plus 15 live LLDB checks on
a fixture compiled at test time (37 checks on this machine).

## Benchmark

Measured on this machine (arm64 macOS, C+ 0.3.3-alpha release build) —
full table and method in [benchmarks/cgdb/results.md](../../benchmarks/cgdb/results.md).

| Benchmark | Unit | cgdb (C+ frontend) | LLDB batch baseline | Verdict |
| --- | --- | ---: | ---: | --- |
| start-up to breakpoint (break + run) | ms | 445.95 | 434.16 | parity (1.03x) |
| locals query (per op) | ms | 0.130 | 0.020 | cgdb 6.52x slower |
| registers query (per op) | ms | 3.42 | 0.010 | cgdb 342.03x slower |
| memory read 64 B (per op) | ms | 1.35 | 1.14 | cgdb 1.18x slower |
| stepping rate (`next` per second) | steps/s | 281.66 | 262.58 | cgdb 1.07x faster |
| frontend source render (`list`) | ops/s | 191,342 | - | cgdb frontend only |

Run it with `python3 benchmarks/cgdb/bench.py --write`.

## Screenshots

| Locals + source view | Registers pane |
| --- | --- |
| ![locals](../../docs/screenshots/cgdb/tui-local.png) | ![registers](../../docs/screenshots/cgdb/tui-registers.png) |
| **Call stack** | **Memory** |
| ![stack](../../docs/screenshots/cgdb/tui-stack.png) | ![memory](../../docs/screenshots/cgdb/tui-memory.png) |
| **Disassembly** | **Breakpoints** |
| ![disassembly](../../docs/screenshots/cgdb/tui-disasm.png) | ![breakpoints](../../docs/screenshots/cgdb/tui-breakpoints.png) |

The screenshots are real `cgdb --dump-ui` frames rendered to PNG (see
`apps/tools/shots-cgdb.sh`).

## Layout

```text
apps/cgdb/
  build.sh, build.ps1, run.sh
  src/cgdb.cp          frontend: CLI, commands, TUI, batch, selftest
  src/cjson.hp         JSON reader/writer + string buffer
  src/backend.hp       LLDB bridge transport (FIFOs, process, polling)
  src/lldb_bridge.py   LLDB Python-API backend (embedded into the binary)
  dist/cgdb-macos-arm64  release binary
tests/cgdb/            pytest/unittest suite (unit, integration, e2e, negative, pty TUI)
benchmarks/cgdb/       bench.py + measured results.md
docs/screenshots/cgdb/ TUI screenshots
```
