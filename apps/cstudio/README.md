# cstudio — native development studio (IDE) in C+

A real desktop IDE for C+ (and C/C++ sources), written in Modern C+ and running
on SDL3 with no Electron, no web view and no runtime dependencies beyond SDL3.
It opens a project, edits and saves files across tabs, highlights syntax,
extracts symbols, finds/replaces, runs the project's `build.sh` and tests,
turns `c+` compiler output into clickable diagnostics, hosts a real pty
terminal, drives LLDB breakpoints with locals and a backtrace, and speaks LSP
(both as a client and as its own C+ language server).

![cstudio editing the hello-cplus sample project](../../docs/screenshots/cstudio/editor.png)

## Why C+?

* **One native binary, 1.5k lines of GUI.** The whole IDE — window, panels,
  editor, terminal, debugger, language server — compiles through the C+
  compiler to a single ~207 kB SDL3 executable (`c+ ... --release`).
* **Modern C+ only.** Default safe mode (`--default`), `.cp` sources, C+
  stdlib `stdlib/gfx_sdl3.hp` + `stdlib/input.hp` for the window and events,
  `CPLUS_NULLABLE` ownership annotations, no `--legacy-c`, no Objective-C shims.
* **C interoperability where it counts.** POSIX `fork`/`exec`/`pipe`/`poll`,
  `forkpty`, and the C++-free C ABI are used directly for the build runner,
  terminal, LSP transport and LLDB driver.

## Feature matrix

| Area | What works | Status |
| --- | --- | --- |
| Project management | Open a folder (or a file inside it), `.cstudio.json` config, recursive file explorer, auto-open entry point | ✅ |
| Source editor | Tabbed editor (up to 16 tabs), C+ syntax highlighting (keywords, types, strings, numbers, comments, preprocessor, function names), line numbers, current-line highlight, current-line diagnostic markers, cursor rendering, click-to-place cursor, horizontal/vertical scrolling | ✅ |
| Editing | Typing, Enter, Tab, Backspace, Delete, arrows, Home/End, PgUp/PgDn, undo/redo stacks in the buffer (64 deep) | ✅ |
| Save | Save with `Cmd+S` or the SAVE button, dirty markers (`*`) on tabs and in the status bar | ✅ |
| Find / replace | Find bar (substring, case-insensitive), next/prev match, replace current match, replace all, match offset in the status bar | ✅ |
| Symbol navigation | Live outline of functions, structs/classes, enums, typedefs, `#define`s; click a symbol to jump; JSON outline via CLI | ✅ |
| Integrated terminal | Real pty (`forkpty`) running `$SHELL` in the project folder; click to focus, type, arrows, Tab, Ctrl+C/Ctrl+D, Esc to release, ANSI-stripped rendering | ✅ |
| Build integration | Runs the project's `build.sh` (or configured command) in the background; streams output to the OUTPUT panel; status bar shows BUILD OK / BUILD FAILED | ✅ |
| Test integration | Runs the project's test command (defaults to `unittest discover` when `tests/` exists); output in OUTPUT panel; TEST PASS / TEST FAILED | ✅ |
| Compiler diagnostics | Parses `c+`/clang `file:line:col: error|warning|note: msg` into the PROBLEMS panel, error/warning gutter markers, click to jump to the file:line:col | ✅ |
| Debugger | Builds a line-accurate debug binary (lowered C + `clang -g`) and drives LLDB over a pty: line breakpoints, run-to-breakpoint, stop location, `frame variable` locals, `bt` backtrace, F5 continue, F10 step over, F11 step in | ✅ (LLDB only; see gaps) |
| LSP client | JSON-RPC stdio client: `initialize`/`initialized`, `didOpen`, `didChange`, `publishDiagnostics` merged into PROBLEMS, plus a CLI probe that requests symbols/hover/definition | ✅ |
| LSP server | `cstudio --lsp`: a C+ language server with document symbols, hover, same-file and cross-file definition, live `c+ check` diagnostics for in-memory buffers, `shutdown`/`exit` | ✅ |
| Configuration & themes | `.cstudio.json` (name, entry, build, test, lsp, theme); 3 built-in themes (`dark`, `midnight`, `paper`) cycled live with the THEME button | ✅ |

## Honest gaps

* **Windows:** not supported yet — the terminal/runner/LSP use POSIX pty/fork/
  poll and need a ConPTY port (the C+ 0.4.0-alpha release does ship Windows
  compiler archives); `build.ps1` exits with that explanation.
* **Linux:** `build.sh` links SDL3 the same way as macOS; it was not run on a
  Linux machine in this batch (the SDL3 facade `stdlib/gfx_sdl3.hp` is the same
  one used by the other SDL3 apps). macOS arm64 is the tested platform.
* **Debugger:** LLDB is macOS-only in this build. Breakpoints are line
  breakpoints resolved by LLDB (a line with no code resolves to the next
  executable statement); the debugger does not evaluate watch expressions or
  edit variables. Debug builds compile the single entry translation unit
  (the usual C+ single-file-per-program layout).
* **Editor:** no multi-cursor, no selection copy/paste, no mouse drag, no word
  wrap, no auto-complete popup, no code folding. Horizontal scrolling is not
  wired (long lines are clipped at the editor edge).
* **LSP:** completion is advertised but no completion items are returned by
  the built-in server; diagnostics re-run `c+ check` on change (debounced
  900 ms), which is fast but not incremental.
* **Fonts:** the SDL debug bitmap font (8×16 px) — crisp and dependency-free,
  not a vector font.

## Screenshots

| | |
| --- | --- |
| ![Live LSP diagnostics and compiler build failure](../../docs/screenshots/cstudio/diagnostics.png) | ![Clicking a diagnostic jumps to the error](../../docs/screenshots/cstudio/diagnostic-jump.png) |
| Build failed: compiler diagnostics in PROBLEMS + OUTPUT, LSP diagnostics and gutter markers | Clicking the diagnostic row jumps the cursor to `main.cp:13:42` |
| ![Tests running from the IDE](../../docs/screenshots/cstudio/tests.png) | ![Integrated pty terminal](../../docs/screenshots/cstudio/terminal.png) |
| TEST button runs the project's tests (TEST PASS) | The integrated pty terminal (`ls src`, `echo pty-ok`) |
| ![LLDB debugger stop with locals](../../docs/screenshots/cstudio/debugger.png) | ![Midnight theme](../../docs/screenshots/cstudio/theme-midnight.png) |
| DEBUG: stopped at `main.cp:13` in `main`, locals `banner` and `n = 30` | THEME button cycles `dark → midnight → paper` live |
| ![Find bar with a match](../../docs/screenshots/cstudio/find.png) | ![Find bar focused](../../docs/screenshots/cstudio/find-bar.png) |

The live GUI was driven end-to-end with mouse and keyboard automation on
macOS: open the sample project, edit `src/main.cp`, SAVE (file verified on
disk), BUILD (diagnostics shown), click the diagnostic, fix the error, SAVE,
BUILD → `BUILD OK`, TEST → `TEST PASS`, type in the pty terminal, set a
breakpoint at line 13 and hit it in LLDB, cycle the theme and search with the
find bar.

## How it works

| File | Lines | Responsibility |
| --- | --- | --- |
| `src/studio.h` | 266 | Shared types (documents, symbols, diagnostics, themes, config, proc/pty/LSP/LLDB) and module interfaces |
| `src/studio_core.cp` | 1514 | Text buffer with undo/redo, find/replace, C+ lexer, symbol extractor, diagnostic parser, JSON helpers, config, project scan/search, themes |
| `src/studio_proc.cp` | 1473 | Child process runner, pty terminal, LSP framing + server + client probe, LLDB driver, debug build |
| `src/studio_gui.cp` | 1349 | SDL3 IDE shell: layout, rendering, mouse/keyboard, panels, live integration |
| `src/main.cp` | 541 | CLI dispatch, headless commands, 13 built-in selftest checks |
| `tests/cstudio/test_cstudio.py` | 564 | 40 end-to-end tests |
| `benchmarks/cstudio/bench.py` | 112 | Benchmarks |

The modules are compiled as one translation unit (C+ include model), which
keeps the release binary self-contained.

### Editor pipeline

* **Buffer** — a growable byte buffer with a byte cursor; line/column mapping
  is computed from newlines; undo/redo keeps up to 64 full snapshots.
* **Lexer** — one pass over the buffer produces `(start, len, kind)` tokens
  (comments, strings, numbers, preprocessor lines, keywords, type words,
  function-call identifiers, punctuation); the editor paints one line at a
  time from token runs clipped to the visible region.
* **Symbols** — a line-oriented scanner at brace depth 0 extracts function
  definitions (signature + name + line/col), structs/classes/enums/typedefs
  (including anonymous `typedef struct { ... } Name;`) and `#define`s.
* **Diagnostics** — output lines matching `path:line[:col]: severity: message`
  are split into `(file, line, col, severity, message)`; relative paths are
  resolved against the project root; `c+ check` output is parsed the same way.

### Processes, terminal, LSP and LLDB

* **Build/test runner** — `pipe` + `fork` + `exec /bin/bash -c`, non-blocking
  reads pumped from the GUI loop; when the process exits the output is parsed
  into diagnostics.
* **Terminal** — `forkpty` with `TERM=xterm-256color`, 140×12 initial size;
  input is written straight to the master fd; output is ANSI-stripped before
  rendering.
* **LSP transport** — `Content-Length: N\r\n\r\n` framing over pipes on both
  sides. The server keeps in-memory documents, writes the buffer to a temp
  file beside the real file for `c+ check` (so relative includes resolve) and
  publishes LSP diagnostics; hover/definition/symbols are computed from the
  buffer with the same symbol extractor as the outline.
* **LLDB** — the C+ compiler's `--debug` object map points at deleted temp
  objects, so `cstudio` produces a line-accurate debug build itself:
  `c+ <entry> --emit-c .cstudio/debug.c`, then
  `clang -g -O0 -std=gnu17 -I<sdk> ... -o .cstudio/cstudio-debug` (the lowered C
  keeps `#line` directives back to the `.cp` files). LLDB runs on a pty; the
  driver sends command lines and waits until the prompt ends the output, then
  parses `frame #0 ... at file:line:col` plus `frame variable` / `bt`.

## Build

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"   # c+ 0.4.0-alpha
cd apps/cstudio
./build.sh                # -> bin/cstudio, dist/cstudio-macos-arm64
```

`build.sh` honors `$CPLUS` and accepts `--release` (default) / `--debug`. On
macOS it links the Homebrew SDL3 (`brew install sdl3`); on Linux it links the
system `SDL3`. Windows: see `build.ps1` (POSIX pty/fork port needed; explains why).

```sh
./bin/cstudio samples/hello-cplus      # open the sample project in the IDE
./bin/cstudio samples/hello-cplus/src/main.cp   # open one file (project = its folder)
```

## Using the IDE

![IDE with the midnight theme](../../docs/screenshots/cstudio/theme-midnight.png)

* **Top bar** — `SAVE`, `BUILD`, `TEST`, `DEBUG`, `THEME`, `FIND` buttons.
* **Explorer** (left) — project files; click to open in a new tab.
* **Tabs** — active file highlighted; `x` closes a tab; `*` marks unsaved changes.
* **Editor** — click to place the cursor, type to edit; line numbers turn red
  /amber for lines with diagnostics.
* **Right sidebar** — `OUTLINE` (click a symbol to jump) above `PROBLEMS`
  (click a diagnostic to jump to its file/line/column).
* **Bottom panel** — `OUTPUT` (build/test log), `TERMINAL` (pty, click to
  focus, Esc to release), `DEBUG` (stop location, locals, hint keys).
* **Status bar** — file + dirty flag, Ln/Col, language, last action/LSP/build
  status, LSP state and the active theme.

### Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `Cmd+S` | Save active file |
| `Cmd+F` | Find bar (Enter next, Up previous, Esc close) |
| `Cmd+H` | Find + replace (Tab switches field, `Cmd+R` replaces current match) |
| `Cmd+B` / `Cmd+T` / `Cmd+D` | Build / Test / Debug |
| `Cmd+Z` / `Cmd+Shift+Z` | Undo / redo |
| `Cmd+W` / `Cmd+Q` | Close tab / quit |
| `F5` / `F10` / `F11` | Debug: continue / step over / step in |
| `Cmd+`-click-free alternative | All actions also work from the top-bar buttons |

In the terminal panel: click the panel to focus, type normally, `Esc` returns
keyboard focus to the editor.

## CLI reference

```
cstudio [project-dir|file]                    open the IDE (SDL3 window)
cstudio --gui <path>                          same, explicit
cstudio --outline <file> [--json]             list functions/structs/enums/defines
cstudio --highlight <file>                    dump syntax tokens (line:col kind text)
cstudio --diagnostics <file|dir> [--json]     run the C+ compiler and parse diagnostics
cstudio --build <dir> [--json]                run the project's build command, parse diagnostics
cstudio --test <dir>                          run the project's tests
cstudio --search <dir> <query>                case-insensitive project search
cstudio --edit <file> [--replace <old> <new> | --all-replace <old> <new>] [--save]
cstudio --config <dir>                        print the resolved project configuration
cstudio --themes                              list built-in themes
cstudio --lsp                                 run the C+ language server on stdio
cstudio --lsp-probe <file> [--server <cmd>]   drive an LSP server with the JSON-RPC client
cstudio --term-probe <command...>             run a command in the pty terminal
cstudio --debug-info <dir>                    prepare a line-accurate debug build
cstudio --debug-probe <dir> <file> <line>     LLDB: break at file:line, run, dump state
cstudio --selftest                            run the built-in unit tests (13 checks)
cstudio --version
```

Examples:

```sh
cstudio --outline samples/hello-cplus/src/greeter.cp
cstudio --diagnostics /tmp/broken.cp --json
cstudio --build samples/hello-cplus
cstudio --test samples/hello-cplus
cstudio --search samples/hello-cplus greeter
cstudio --edit /tmp/note.cp --all-replace old new --save
cstudio --lsp-probe samples/hello-cplus/src/greeter.cp
cstudio --debug-probe samples/hello-cplus src/main.cp 13
cstudio --term-probe "printf hi; exit 0"
```

`--outline`, `--diagnostics`, `--build` and `--search` exit non-zero on
errors/misses so they compose in scripts.

## The sample project

`samples/hello-cplus` is a real C+ project used by the tests and for live
demos:

```
.cstudio.json          name, entry, build, test, theme
build.sh               c+ src/main.cp ... -o bin/hello
src/main.cp            entry point
src/greeter.cp         Greeting struct + greeter_banner/greeter_twice
tests/test_hello.py    unittest that builds and runs the binary
```

Open it with `./bin/cstudio samples/hello-cplus`. Put the cursor on line 13
and press DEBUG to hit the breakpoint in `main`.

## Configuration

`.cstudio.json` at the project root (all keys optional):

```json
{
  "name": "hello-cplus",
  "entry": "src/main.cp",
  "build": "./build.sh",
  "test": "python3 -m unittest discover -s tests",
  "lsp": "",
  "theme": "dark"
}
```

Defaults when a key is omitted: `name` = folder name; `entry` = `src/main.cp`
or `main.cp` if present; `build` = `./build.sh` if present, else
`c+ <entry> -o bin/app`; `test` = `./test.sh` if present, else
`python3 -m unittest discover -s tests` when `tests/` exists; `lsp` = built-in
server (`cstudio --lsp`); `theme` = `dark`.

Themes (`dark`, `midnight`, `paper`) define background, panels, borders, text,
selection, cursor, syntax colors (keyword, type, string, number, comment,
preprocessor, function, punctuation) and status colors (error, warning, ok).

## Shared IDE interface decisions

These are the contracts cstudio exposes to the rest of the showcase; sibling
projects (`cvi`, `csh`, `csqlite`) are independent and do not need to consume
anything here.

1. **Project descriptor** — `.cstudio.json` (JSON object; keys `name`, `entry`,
   `build`, `test`, `lsp`, `theme`) at the project root. Any file-based
   project can be opened; the descriptor only overrides defaults.
2. **Build/test contract** — the IDE runs the project's build and test
   commands from the project root with `/bin/bash -c`. Exit code 0 is success;
   any non-zero exit switches the panel to BUILD FAILED / TEST FAILED.
3. **Diagnostic grammar** — diagnostics are `clang`-style
   `path:line[:col]: error|warning|note: message`, resolved relative to the
   project root. `cstudio --diagnostics <file|dir> --json` emits one JSON
   object per line: `{"file","line","col","severity","message"}`.
4. **Symbol model** — `(name, kind, line, col, signature)` with kinds
   `function | struct | enum | define | typedef`; `--outline <file> --json`
   and LSP `documentSymbol` (LSP kinds 12/23/10/14/26) use the same model.
5. **LSP transport** — standard `Content-Length` framed JSON-RPC 2.0 over
   stdio. `cstudio --lsp` implements `initialize`, `initialized`,
   `textDocument/didOpen`, `didChange`, `didClose`, `documentSymbol`, `hover`,
   `definition`, `publishDiagnostics`, `shutdown`, `exit`; unknown methods
   return JSON-RPC error `-32601`. Any external server (e.g. `clangd`) can be
   used by setting `"lsp": "clangd"` or `--lsp-probe --server`.
6. **Debugger** — `--debug-info <dir>` produces a line-accurate binary at
   `<dir>/.cstudio/cstudio-debug`; `--debug-probe <dir> <file> <line>` prints
   one JSON line `{"binary","breakpoint","stopped","file","line","func",
   "vars","backtrace"}` and exits 0 only when the breakpoint was hit.
7. **Headless parity** — every GUI capability with an observable state has a
   CLI entry point (`--outline`, `--highlight`, `--diagnostics`, `--build`,
   `--test`, `--search`, `--edit`, `--lsp-probe`, `--term-probe`,
   `--debug-probe`) so tests and other tools can drive it without a display.
8. **Platform** — macOS arm64 is the reference platform (SDL3 from Homebrew);
   Linux is expected to build via the same `build.sh`; Windows needs a POSIX
   pty/fork port (documented in `build.ps1`).

## Tests

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
python3 -m unittest discover -s tests/cstudio -t tests/cstudio -p 'test_*.py'
```

40 tests, all passing on macOS arm64:

* CLI basics and 13 built-in selftest checks (`SELFTEST PASS 13/13`).
* Outline, highlighting, diagnostics parsing (text + JSON), build/test
  integration on real C+ projects (pass and fail).
* Project search, config resolution, themes, headless editing with save.
* LSP: a Python JSON-RPC client drives `cstudio --lsp` (initialize,
  documentSymbol, hover, same-file + cross-file definition, live diagnostics
  for unsaved buffers, didChange, unknown-method error, null hover) and the
  built-in client probe drives the server.
* Pty terminal capture and exit codes.
* LLDB: line-accurate debug build, breakpoint on `src/main.cp:8`, locals with
  `value = 21`, backtrace frame `main`; negative case for a project without
  an entry file.
* SDL3 window launch with the real window title `cstudio - hello-cplus`.

## Benchmarks

Measured on this machine (Apple Silicon MacBook Pro, macOS arm64) with
`python3 benchmarks/cstudio/bench.py`; numbers are medians of 3–10 runs:

| Benchmark | Median | Notes |
| --- | ---: | --- |
| Startup (`cstudio --version`) | 12.00 ms | 10 runs, median |
| Outline: 226 symbols from `uq.cp` (264 kB) | 19.01 ms | full-file symbol scan |
| Highlight: 73,735 tokens from `uq.cp` | 36.09 ms | 7.32 MB/s, ~2.04M tokens/s |
| Project search: 18 hits over 206 kB | 14.74 ms | 14.36 MB/s; `rg -i -n` takes 10.21 ms → cstudio is 1.44× slower |
| LSP round-trip (`--lsp-probe`) | 880.63 ms | spawns the server + `c+ check` (compiler dominates) |
| Built-in selftest (13 checks incl. pty) | 30.48 ms | `SELFTEST PASS 13/13` |
| Diagnostics parse overhead | 7–11 ms | over plain `c+ check` (190–260 ms, compiler-bound) |

Full results and caveats: [`benchmarks/cstudio/results.md`](../../benchmarks/cstudio/results.md).

## License

MIT, like the rest of the showcase.
