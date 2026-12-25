# ctmux — a terminal multiplexer in Modern C+

`ctmux` is a tmux-style terminal multiplexer written in Modern C+ 0.3.3-alpha.
A per-session server owns the pseudo-terminals, windows and panes, so sessions
survive detaching and reattaching; clients talk to the server over a Unix
domain socket. Each pane runs its own shell on a POSIX pty and feeds a small
VT screen model with a per-pane scrollback ring.

![ctmux two panes with the status bar](../../docs/screenshots/ctmux/two-panes.png)

## Why C+

A multiplexer is an event loop, a PTY driver and a terminal emulator — tight
integer and byte loops over fixed-size cell grids and escape sequences, with
process and file-descriptor lifetimes that must be exact. C+ keeps C's control
over the POSIX pty/socket APIs and adds deterministic ownership for the screen
buffers, scrollback and server state (`class` + `drop()`), bounds-checked array
indexing and compile-time nullability (`CPLUS_NULLABLE`) for the optional
lookups such as "the current window".

## Features

- **Sessions** — one server process per session, named sessions (`-s name`),
  detach (`prefix d` or closing the terminal) and reattach, session list (`ls`),
  rename, kill-session, kill-server, and automatic exit when the last shell
  exits.
- **Windows** — create (`prefix c`), next/previous (`n`/`p`), select by index
  (`0`–`9`), rename (`prefix ,`, prompt), kill (`prefix &`), and `new-window`,
  `select-window`, `next-window`, `prev-window`, `rename-window`,
  `kill-window` CLI commands.
- **Panes** — split left/right (`prefix %`) or top/bottom (`prefix "`), up to
  12 panes per window with a binary split tree; resize follows the client
  terminal (SIGWINCH → `TIOCSWINSZ`); select panes with `prefix h/j/k/l` or the
  arrow keys after the prefix, cycle with `prefix o`; zoom with `prefix z`;
  kill with `prefix x`.
- **PTY per pane** — `posix_openpt` / `grantpt` / `unlockpt` / `ptsname`, a
  child that calls `setsid()`, `TIOCSCTTY`, `dup2`s the slave and `exec`s the
  shell (`$CTMUX_SHELL`, `$SHELL`, `/bin/sh`). Output is read non-blocking from
  the master and fed into the pane's screen model.
- **VT screen model** — UTF-8 text, CR/LF/BS/TAB, cursor motion (`CUU/CUD/CUF/CUB/CUP/CHA/VPA`),
  erase (`ED/EL`), insert/delete lines and characters (`IL/DL/ICH/DCH/ECH`),
  scroll regions (`DECSTBM`), 16/256/truecolour SGR, reverse/bold/dim/italic/underline,
  save/restore cursor, window titles (OSC 0/2), unknown sequences ignored.
- **Scrollback** — per-pane ring buffer (default 2000 lines, `CTMUX_HISTORY`
  overrides it) of plain-text lines pushed off the top of the screen.
- **Copy mode** — `prefix [` enters; arrow keys / `j` `k` / `PgUp` `PgDn` /
  `g` `G` move through the scrollback; `/` searches case-insensitively (newest
  match first, wraps around); `n`/`N` repeat the search in either direction;
  `y` yanks the selected line to the clipboard with OSC 52; `q` leaves.
- **Status bar** — session name, window list with the active window marked `*`,
  `PREFIX` / `[COPY]` mode indicators, transient messages, and a clock.
- **Key binding table** — prefix key `C-b` by default (`CTMUX_PREFIX=C-a..z` or
  a single character to change it); `prefix ?` shows the binding help overlay;
  `prefix C-b` sends a literal prefix key to the pane.
- **CLI / scriptability** — `capture-pane [-p]`, `capture-screen [--width W --height H]`
  (composited frame as plain text), `send-keys` with named keys (`Enter`,
  `Tab`, `C-c`, arrows, `PgUp`/`PgDn`, `Home`/`End`), `list-windows`,
  `list-panes`, `ls`, `split-window`, `kill-pane`, `zoom`, `keybindings`.
- **Introspection** — `--version`, `--help`, `--selftest` (36 unit checks) and
  `--bench` (emulator / render / search micro-benchmarks).

## Build

Requirements: the C+ compiler (`c+` 0.3.3-alpha) on `PATH` or at
`~/.capy/work/cplus-sdk/bin/c+`; a POSIX system (macOS or Linux).

```sh
./build.sh            # → bin/ctmux and dist/ctmux-macos-arm64
./build.sh --debug    # unoptimised build
./run.sh --help
```

`build.sh` honours `$CPLUS` and the `--release`/`--debug` argument, and prints
`bin/ctmux` as its last line so `scripts/build-all.sh` can pick it up.

| Platform | Status |
| --- | --- |
| macOS arm64 | ✅ built and tested (`dist/ctmux-macos-arm64`) |
| Linux x86_64 | ✅ POSIX-only code (pty, Unix sockets, termios, poll); build with `./build.sh` |
| Windows | ❌ not supported — `build.ps1` exits with an explanation (POSIX pty APIs are required; use WSL2) |

## Usage

```sh
# start a session and attach to it (creates "main" and attaches)
ctmux

# start a detached session, then attach / list / inspect / kill
ctmux new-session -d -s work
ctmux ls
ctmux attach -t work
ctmux split-window -t work -v
ctmux send-keys -t work "echo hello" Enter
ctmux capture-pane -t work
ctmux capture-screen -t work --width 80 --height 20
ctmux kill-session -t work
```

Inside an attached client type the prefix (`Ctrl-b`) followed by:

| Key | Action |
| --- | --- |
| `"` | split pane top / bottom |
| `%` | split pane left / right |
| `c` | create a new window |
| `n` / `p` | next / previous window |
| `0`–`9` | select window by index |
| `,` | rename the current window |
| `$` | rename the session |
| `&` | kill the current window |
| `x` | kill the active pane |
| `o` | cycle panes |
| `h` `j` `k` `l` / arrows | select pane left / down / up / right |
| `z` | zoom the active pane (toggle) |
| `[` | copy mode (scrollback, `/` search, `n`/`N`, `y` yank, `q` quit) |
| `d` | detach (the session keeps running) |
| `?` | toggle the key-binding help overlay |
| `r` | force a redraw |
| `C-b` | send a literal prefix key to the pane |

Environment: `CTMUX_TMPDIR` (socket directory, default `/tmp/ctmux-<uid>`),
`CTMUX_SHELL`, `CTMUX_PREFIX`, `CTMUX_HISTORY`.

### How it works

```mermaid
flowchart LR
    client[ctmux attach<br/>raw tty client] -- "ATTACH w h\n / keys / \0RESIZE" --> server
    server[ctmux --server<br/>session process] --> layout[window / split tree]
    layout --> pane1[pane 0<br/>VT screen + scrollback]
    layout --> pane2[pane 1<br/>VT screen + scrollback]
    pane1 <-- pty master --> sh1[shell process]
    pane2 <-- pty master --> sh2[shell process]
    server -- ANSI frames --> client
    cli[ctmux ls / send-keys / capture-pane] -- one-shot request --> server
```

The server (`ctmux --server <name> <cols> <rows>`, forked and detached by
`new-session`) polls the listening socket, the attached client and every pane
master in one `poll()` loop, reaps exited shells with `waitpid(WNOHANG)`,
resizes panes when the client reports a new size, and renders a composited
frame (pane borders + status bar) to the attached client whenever state is
dirty. One-shot CLI commands (`ls`, `capture-pane`, `capture-screen`,
`send-keys`, `list-windows`, actions) connect to the same socket, send one
request line and print the response.

## Tests

```sh
python3 -m unittest tests/ctmux/test_ctmux.py -v    # 17 end-to-end tests
python3 -m unittest tests/ctmux/test_ctmux.py       # via scripts/test-all.sh ctmux
./bin/ctmux --selftest                              # 36 unit checks inside the binary
```

The suite drives the real binary over the CLI and through a real pseudo-terminal
(attach, type, detach, reattach, copy mode, resize, prefix bindings) — see
[tests/ctmux/README.md](../../tests/ctmux/README.md) for the full list.

## Benchmark

Measured on this machine with `python3 benchmarks/ctmux/bench.py --write`; full
table and method in [benchmarks/ctmux/results.md](../../benchmarks/ctmux/results.md).

| Metric | Measured | Baseline |
| --- | --- | --- |
| VT emulator, plain text | 3.3 MB/s | — |
| VT emulator, ANSI-heavy output | 3.1 MB/s | — |
| Frame render + ANSI emit, 80×24 | 1,351 fps (3,988 B/frame) | — |
| Frame render + ANSI emit, 160×48 | 244 fps (11,792 B/frame) | — |
| Scrollback search (2000-line history) | 42.0 µs/query | — |
| `capture-screen` CLI round trip | 6.52 ms | tmux `capture-pane` 9.85 ms (ctmux faster) |
| `new-session -d` | 7.53 ms | tmux `new-session -d` 11.65 ms (ctmux faster) |


## Compatibility matrix

| Feature | tmux | ctmux | Notes |
| --- | --- | --- | --- |
| sessions, windows, panes, splits | ✅ | ✅ | up to 16 windows × 12 panes |
| detach / attach, persistence | ✅ | ✅ | one attached client per session |
| multiple clients on one session | ✅ | ❌ | a second `attach` is refused with a message |
| prefix key + key binding table | ✅ | ✅ | `CTMUX_PREFIX` changes the prefix |
| copy mode: scroll, search, yank | ✅ | ✅ | yank is a whole-line OSC 52 clipboard copy, no visual selection |
| scrollback search | ✅ | ✅ | case-insensitive substring, wraps around |
| scrollback colour/attributes | ✅ | ❌ | history stores plain text (trailing blanks trimmed) |
| status bar | ✅ | ✅ | session, windows, mode, message, clock |
| mouse support | ✅ | ❌ | not implemented (keyboard only) |
| pane resize by mouse/drag | ✅ | ❌ | panes split 50/50; `z` zoom fills the window |
| full-screen apps (vim, less, htop) | ✅ | ✅ | alt-screen switches are accepted as no-ops; cursor-addressed drawing works |
| terminal emulation coverage | full VT100/xterm | subset | no 8-bit C1 controls, no DEC line-drawing charset, no double-width cells |
| scriptable commands | ✅ | ✅ | `send-keys`, `capture-pane`, `capture-screen`, `list-*` |
| configuration file | ✅ | ❌ | only the environment variables above |
| Windows | ✅ (via WSL) | ❌ | POSIX pty required |

## Screenshots

![ctmux: two panes, scrollback and status bar](../../docs/screenshots/ctmux/two-panes.png)

![ctmux: copy mode search over the scrollback](../../docs/screenshots/ctmux/copy-mode.png)
