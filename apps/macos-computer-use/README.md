# macos-computer-use — Accessibility + CoreGraphics automation CLI in C+

A macOS desktop-automation CLI written in C+ with a small Objective-C shim.
It lists windows, captures screenshots, and drives the pointer, keyboard,
scroll wheel and clipboard through the real system APIs:

```
permissions  windows  screenshot  move  click  type  key  scroll  clipboard  activate
```

## Why C+

- **Micro-footprint driver**: ~11 ms to start, ~83 ms to enumerate every
  on-screen window via `CGWindowListCopyWindowInfo`; the release binary is
  ~123 KiB linked against the system frameworks.
- **C+ for the CLI and permission gates** — argument validation, exit codes,
  JSON/Markdown-free plain output, and explicit permission checks that fail
  with a clear message before touching an API — **Objective-C shim only where
  required** (`src/shim.m`, plain C ABI): `AXUIElement`/`AXIsProcessTrusted`,
  `CGEvent`, `CGWindowList`, `CGDisplay`, `CGImageDestination`,
  `NSPasteboard`, `NSRunningApplication`.
- **Honest failure modes**: missing Accessibility or Screen Recording
  permission returns a dedicated exit code (4 / 3) with instructions and a
  `permissions --request` prompt trigger, instead of a silent no-op.

## Agent tool surface (blood-computer-use parity)

Modelled on robzilla1738/blood-computer-use's six tools and the same command
surface, on top of the accessibility (AX) tree of any window:

| Command | What it does |
| --- | --- |
| `tools [--mode read\|ask\|full]` | print the tool JSON (`guide` + `tools` with JSON schemas and annotations) |
| `view [--window W] [--find WORD] [--read] [--json] [--depth N]` | accessibility outline of a window with refs (`- button "7" [ref=e14]`) |
| `act <steps-json> [--window W]` | run steps: `click`, `double_click`, `right_click`, `type`, `press`, `scroll`, `wait`, `menu`, `window` — by `ref`, by `role`+`name`, or by `at: [x, y]` |
| `look <file.png> [--window W\|screen]` | capture a window or the screen |
| `open <app> [files ...]` | open an app (optionally with files or URLs) |
| `script [--language applescript\|javascript] <code>` | run AppleScript / JXA through `osascript` |
| `call <tool> [json] [--mode M] [--picture f]` | run one tool and print what it says |
| `run [--mode M]` | read `{"tool": ..., "given": {...}}` JSONL lines on stdin, answer with `{"text": ..., "refused": false}` JSONL |
| `mcp [--mode M]` | serve `initialize` / `tools/list` / `tools/call` over MCP on stdio |

```sh
macos-computer-use windows
macos-computer-use view --window Calculator
macos-computer-use act '{"window":"Calculator","steps":[{"do":"click","name":"7"},{"do":"click","name":"Multiply"},{"do":"click","name":"6"},{"do":"click","name":"Equals"}]}'
macos-computer-use call script '{"code":"return 6 * 7"}'
macos-computer-use mcp --mode full
```

Modes: `read` looks and never acts (mutating tools are refused with
`mode read: ...`), `ask` (default) and `full` allow the tools; the original's
confirmation dialog is not reproduced in the CLI.

## Build (macOS only)

```sh
sh build.sh
# -> bin/macos-computer-use  and  dist/macos-computer-use-macos-arm64
```

Requires `clang` (Objective-C / ARC) and the C+ compiler (`c+` v0.3.3-alpha).
The build script compiles `src/shim.m` with clang and links it with the C+
CLI:

```sh
c+ build src/main.cp --release --no-werror -o bin/macos-computer-use -- \
   obj/shim.o -framework ApplicationServices -framework CoreGraphics \
   -framework Foundation -framework AppKit -framework UniformTypeIdentifiers
```

**Windows:** unsupported by design (Accessibility, CoreGraphics and AppKit
have no Windows equivalent). `build.ps1` documents the reason and suggests
alternatives. **Linux:** same — this is a macOS automation tool.

## Permissions

macOS gates these APIs per *responsible app* (Terminal, iTerm, your IDE's
integrated terminal, ...):

| Permission | Needed for | System Settings path |
| --- | --- | --- |
| Screen Recording | `windows` (window titles), `screenshot` | Privacy & Security → Screen Recording |
| Accessibility | `move`, `click`, `type`, `key`, `scroll`, `activate` | Privacy & Security → Accessibility |

```sh
macos-computer-use permissions            # accessibility: granted / screen-recording: granted
macos-computer-use permissions --request  # trigger the system prompts
macos-computer-use permissions --json     # {"accessibility":true,"screen_recording":true}
```

When a permission is missing the command prints exactly what is missing and
which pane to grant it in, and exits with:

| Exit code | Meaning |
| --- | --- |
| 0 | success |
| 1 | command failed (API error, unknown key name, ...) |
| 2 | usage error |
| 3 | screen-recording permission missing |
| 4 | accessibility permission missing |

## Usage

```sh
macos-computer-use windows                      # table: id, pid, layer, app, x, y, w, h, title
macos-computer-use windows --json --limit 50
macos-computer-use screenshot shot.png          # main display (PNG)
macos-computer-use screenshot win.png --window 1234   # one window by id
macos-computer-use move 400 300
macos-computer-use click 400 300                # left click; --right, --double
macos-computer-use type "Hello from C+ ✓"       # unicode via CGEvent unicode strings
macos-computer-use key return                   # also: tab, escape, delete, up/down/left/right,
macos-computer-use key cmd+shift+t              #   cmd+a, cmd+s, ctrl+c, alt+left, f1..f6, ...
macos-computer-use scroll -5 --at 600 400       # negative = scroll down; optional --at
macos-computer-use clipboard set "hello" && macos-computer-use clipboard get
macos-computer-use activate TextEdit            # by app name, bundle id or pid; opens with `open -a` if needed
```

Coordinates are screen points (top-left origin), the same coordinate space as
`windows` output.

## Tests

```sh
python3 tests/macos-computer-use/test_macos_computer_use.py -v
```

14 end-to-end tests against a **non-destructive target**: a scratch TextEdit
document opened from a temp file. They verify permissions, window listing
(text + JSON), full-display and per-window PNG screenshots (dimensions checked
by parsing the PNG header), clipboard round-trip (cross-checked with
`pbpaste`), pointer move/scroll, key combos, unicode typing into TextEdit
(saved with `cmd+s` and confirmed by reading the file), and the forced
missing-permission error paths (`MCU_FORCE_NO_PERMISSIONS=1`). See
[`tests/macos-computer-use/README.md`](../../tests/macos-computer-use/README.md).

## Benchmark

Measured on this machine (Apple Silicon MacBook Pro, macOS 27.2.0, arm64,
3360×2100 display) with
`python3 benchmarks/macos-computer-use/bench.py --write`; full table in
[`benchmarks/macos-computer-use/results.md`](../../benchmarks/macos-computer-use/results.md):

| Operation | macos-computer-use (C+ release) | Baseline |
| --- | ---: | ---: |
| Binary size | 125,552 B (122.6 KiB) | — |
| Cold start `version` (median of 30) | 11.39 ms | python3 -c pass: 25.66 ms |
| Cold start `permissions --json` (median of 30) | 34.88 ms | — |
| `windows --json` (median of 20) | 83.51 ms | — |
| Clipboard set+get round-trip (median of 15) | 28.83 ms | pbpaste: 11.50 ms |
| Full-display screenshot (3360×2100, median of 5) | 416 ms · 6.9 MB PNG | screencapture -x: 313 ms |
| Type 110 chars into TextEdit | 351 ms (313 chars/s) | — |

## Modern C+

The CLI is Modern C+ in the compiler's default mode (no `--legacy-c`, no
`--no-werror`). Only the Apple Accessibility/CoreGraphics/AppKit calls stay
native behind the Objective-C shim (`src/shim.m`); every structure, container
and lifetime in `src/main.cp` uses the C+ stdlib:

- `stdlib/arena.hp` arenas (`class ArenaBuffer`, `class WindowList`) own the
  clipboard buffer and window snapshot list; their `drop()` destroys the arena.
- `string<arena>` (`stdlib/ctl/string.hp`) joins typed and clipboard text from
  `argv` without heap allocation.
- C+ classes with constructors and `drop()` (`WindowList`, `ArenaBuffer`) own
  all lifetimes deterministically.

## Layout

```
apps/macos-computer-use/
  src/main.cp     Modern C+ CLI: argument parsing, permission gates, arena-owned data, output formatting
  src/shim.h      C ABI to the Objective-C shim
  src/shim.m      AX/CG/AppKit implementation (clang, ARC)
  build.sh        macOS build (clang shim + c+ link)
  build.ps1       documents Windows as unsupported (macOS-only frameworks)
  obj/, bin/      build outputs (git-ignored)
```

## Screenshots

![macos-computer-use CLI: permissions, windows, clipboard, screenshot](../../docs/screenshots/macos-computer-use/cli-terminal.png)

![TextEdit scratch document typed, saved and captured by macos-computer-use](../../docs/screenshots/macos-computer-use/textedit-typed.png)
