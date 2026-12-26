# Fleam IDE — Modern C+ port of anartz/Blood-Ide

A full desktop IDE for **C+ and Blood** projects, written from scratch in Modern
C+: one SDL3 window with tabs, a file explorer, editing with selection and
undo, find/replace, completion, hover and go-to-definition served by its own
C+ language server, compiler diagnostics in the margin and a Problems panel, a
real debugger driven by `lldb-dap`, a run/test pipeline, and an in-window
console where errors are clickable.

It is a standalone application (`apps/fleam-ide`), not an extension of
`apps/cstudio`: its own text UI, its own buffer model, its own protocol. It
reproduces the feature set of the original **Fleam** editor (part of
[anartz/Blood-Ide](https://github.com/anartz/Blood-Ide) — the Blood-language
IDE), and it ports it to Modern C+ where the original leaned on a Blood TUI
and an external `blood lsp` process.

![Fleam IDE editor](../../docs/screenshots/fleam-ide/01-editor.png)

> All screenshots are in [docs/screenshots/fleam-ide](../../docs/screenshots/fleam-ide)
> and are actual frames rendered by the SDL3 build (`--ui-demo`).

## Feature parity with the original Fleam

| Area | Original Fleam (Blood) | This port (Modern C+) |
| --- | --- | --- |
| Editor buffer | text buffer with cursor, undo/redo | multi-doc tab model, snapshot undo/redo, selection, tab/shift-tab indent |
| Tabs | open/save/close, switch | `Ctrl+S`, `Ctrl+W`, `Ctrl+N`, tab bar with active marker and unsaved dot |
| File explorer | tree panel | clickable tree in the sidebar, `Ctrl+O` folder switch, new file, rename (F2), delete, folder filter |
| Find / replace | find next/prev, replace | `Ctrl+F`, `Ctrl+H`, whole-file replace, match highlighting, `Shift+Ctrl+F` folder search with hits list |
| Completion | LSP / keyword completion | built-in index: keywords, in-file and project symbols, struct fields after `.`, `Ctrl+Space` popup, `Tab` accepts |
| Hover / go to definition | LSP hover, definition | `F1` hover card (declaration + doc comment), `F12` jumps to the symbol's line, `Alt+Left` goes back |
| Diagnostics | `blood check` parse | `F7` runs the configured checker (`c+ check`), parses `file:line:col: severity:` lines, inline message at end of line + Problems panel + error list in console |
| Language server | external `blood lsp` | the IDE **is** a C+ LSP server (`fleam-ide --lsp`, stdio, Content-Length framing): `initialize`, `didOpen`, `didChange` (debounced check), `publishDiagnostics`, `completion`, `hover`, `definition`; `lsp` in `.fleam.json` can point at `blood lsp` for Blood projects |
| Debugger | Blood debug protocol | DAP over stdio to `lldb-dap`: `F6` starts a session on a debug build of the current C+ file (via `c+ build -c` + clang link), `F9` breakpoints in the gutter, `F10` over, `F11` into, `Shift+F11` out, `Shift+F5` stop, a Debug sidebar with the stopped frame, locals and evaluated expressions |
| Run / test | run + test commands | `F5` runs `run` from config, `F8` runs `test`, both stream into the console |
| Console | output panel | scrollable, monospace, `file:line` hits are underlined and open the file at that line |
| Themes | dark theme | `midnight` (dark, default) and `light`, from `.fleam.json` |
| i18n | English / Spanish | English and Spanish UI strings (`"lang": "es"`) |
| Keymap | Blood keybindings | `FLEAM_KEYS` table — same actions, captured into a shortcuts overlay (`Shift+F1`) |
| Config | `.fleam.json` | `.fleam.json` read from the project root: `lang`, `theme`, `check`, `run`, `test`, `lsp` with `{file}` / `{self}` / `{dir}` placeholders; defaults for C+ and Blood projects |
| Mouse | terminal grid | click tree entries, tabs, console errors, Problems rows, scroll |

Only thing intentionally narrower than a fully general IDE: this port debugs
**C+** files (lldb-dap). For Blood projects `F6` shows a hint that the Blood
debugger is not wired in — `blood lsp`, `blood check`, `blood test` and
`blood run` still work through the config defaults.

## Build and run

Requires the C+ compiler (v0.3.3-alpha or newer) and SDL3.

```sh
# macOS (Homebrew SDL3), from the repo root
brew install sdl3                # provides /opt/homebrew/{include,lib}
apps/fleam-ide/build.sh          # -> apps/fleam-ide/bin/fleam-ide (+ dist/fleam-ide-macos-arm64)

# Linux (libsdl3-dev)
gcc -lSDL3 ... # see note below; build.sh works when SDL3 headers/libs are on the system paths
apps/fleam-ide/build.sh
```

`build.sh` uses `~/.capy/work/cplus-sdk/bin/c+` when present and otherwise
`c+` from `PATH`, and passes `-I/opt/homebrew/include -- -L/opt/homebrew/lib
-Wl,-rpath,/opt/homebrew/lib -lSDL3` to the C+ build. On Linux drop the
Homebrew prefixes and install `libsdl3-dev`; the same flags work with
`-lSDL3`.

Windows:

```powershell
# build.ps1 mirrors build.sh: requires c+ on PATH and an SDL3 SDK at $env:SDL3
pwsh apps/fleam-ide/build.ps1
```

### Run

```sh
apps/fleam-ide/bin/fleam-ide                      # GUI, starts in the current folder
apps/fleam-ide/bin/fleam-ide apps/fleam-ide/examples/fleam-demo
```

Or `apps/fleam-ide/run.sh [folder]`.

Other modes of the same binary:

| Command | What it does |
| --- | --- |
| `fleam-ide [folder]` | SDL3 desktop IDE window |
| `fleam-ide --headless` | JSON-lines protocol on stdin/stdout driving the whole engine — this is what the tests use |
| `fleam-ide --exec "a; b"` | run protocol commands non-interactively and print each reply |
| `fleam-ide --selftest` | 87 in-process assertions over the buffer, find/replace, index, diagnostics parser, config, i18n and keymap |
| `fleam-ide --lsp` | run the built-in C+ language server on stdio |
| `fleam-ide --ui-demo DIR folder` | scripted GUI tour that writes 9 BMP frames of the real window (how the screenshots were made) |
| `fleam-ide --version`, `--help` | version and usage |

## Keyboard

| Keys | Action |
| --- | --- |
| `Ctrl+S` / `Ctrl+W` / `Ctrl+N` | save / close tab / new file |
| `Ctrl+O` | open folder |
| `F2` | rename the selected tree entry |
| `Ctrl+F` / `Ctrl+H` | find / replace bar (Enter = next, Esc = close) |
| `Shift+Ctrl+F` | search the whole folder (hits list in the sidebar) |
| `F3` / `Shift+F3` | find next / previous |
| `F7` / `F8` / `F5` | check (diagnostics) / test / run |
| `F6` / `Shift+F5` | start debug session / stop it |
| `F9` | toggle breakpoint on the current line |
| `F10` / `F11` / `Shift+F11` | debug step over / into / out |
| `Ctrl+Space` / `Tab` | open completion / accept it |
| `F1` / `F12` / `Alt+Left` | hover card / go to definition / go back |
| `Ctrl+Z` / `Ctrl+Y` | undo / redo |
| `Ctrl+X` / `Ctrl+C` / `Ctrl+V` / `Ctrl+A` | cut / copy / paste / select all |
| `Tab` / `Shift+Tab` | indent / outdent the selection |
| `Shift+F1` | shortcuts overlay |
| `Ctrl+Q` | quit |

## `.fleam.json`

```json
{
  "lang": "en",
  "theme": "midnight",
  "check": "c+ check {file}",
  "run": "c+ build {file} --release -o /tmp/app && /tmp/app",
  "test": "c+ check {file}",
  "lsp": "{self} --lsp"
}
```

A folder with `.cp`/`.hp` files and no config gets the C+ defaults above (with
`run` building into a temp binary); a folder with `.blood` files gets
`blood check {file}`, `blood test {file}`, `blood run {file}`, `blood lsp`.
`{self}` is the running `fleam-ide` binary, so the default language server is
the built-in C+ one.

## Source map

| File | Lines | What it holds |
| --- | --- | --- |
| `src/main.cp` | 96 | mode dispatch: GUI, headless, exec, selftest, lsp, ui-demo |
| `src/fleam_core.hp` | 2469 | Str buffer, path/file IO, `Doc` (edit, undo/redo snapshots, selection, movement, indent, find/replace, highlight tokens, diagnostics parser, tree, folder search), project symbol index, completion, hover, go-to-def, config, i18n, keymap |
| `src/fleam_json.hp` | 322 | JSON DOM with quote/escape and `file:` URI helpers |
| `src/fleam_proc.hp` | 285 | child processes: spawn, read, write, kill, synchronous run |
| `src/fleam_lsp.hp` | 772 | LSP framing + client, and the built-in server (`--lsp`) |
| `src/fleam_dap.hp` | 461 | DAP client over `lldb-dap` |
| `src/fleam_app.hp` | 1145 | IDE state and actions: console, check/test/run/debug, prompts, file ops, `app_tick` |
| `src/fleam_headless.hp` | 519 | JSON-lines protocol for tests and scripting |
| `src/fleam_selftest.hp` | 485 | 87 process-level assertions |
| `src/fleam_ui.hp` | 1448 | SDL3 window: tabs, sidebar, editor, gutter, find bar, prompts, popups, console, status bar |
| `src/fleam_demo_ui.hp` | 136 | `--ui-demo` scripted tour + BMP capture |

## Tests

```sh
cd tests/fleam-ide
python3 -m pytest -q          # or: ./scripts/test-all.sh fleam-ide from the repo root
```

| File | What it covers |
| --- | --- |
| `test_fleam_core.py` | 28 tests: editing, undo/redo, selection, indent, find/replace, folder search, indexing, completion, hover, go-to-def, tree, config, i18n, keymap, save/load, diagnostics parser, `--exec` and `--selftest` |
| `test_fleam_lsp.py` | LSP server and client: `initialize`, `didOpen` diagnostics, completion, hover, definition, live diagnostics through the editor as a client |
| `test_fleam_debug.py` | real session against `lldb-dap`: stop at a breakpoint, read the frame, step, continue |
| `test_fleam_ui.py` | opens the SDL3 window, runs the `--ui-demo` tour, checks all 9 frames are 32-bit BMPs of the right size and differ, and that the GUI process stays up |

See [tests/fleam-ide/README.md](../../tests/fleam-ide/README.md).

## Benchmarks

From [benchmarks/fleam-ide/results.md](../../benchmarks/fleam-ide/results.md),
measured on an Apple Silicon MacBook Pro with the release build:

| Metric | Result |
| --- | --- |
| Cold start, headless CLI | 8.5 ms |
| Insert line + Enter round trip | 479 µs |
| Undo | 56 µs |
| Index a 200-file project | 13.5 ms |
| Completion query | 0.06 ms |
| Find next on a 20k-line file | 1.28 ms |
| Replace all (400 hits) | 4.0 ms |
| `c+ check` round trip (compiler bound) | 985 ms |
| GUI idle RSS | 80.7 MB |
| Release binary | 321 KB |

## Screenshots

| | |
| --- | --- |
| ![Editor](../../docs/screenshots/fleam-ide/01-editor.png) Editor with tabs, explorer, gutter and status bar | ![Find and replace](../../docs/screenshots/fleam-ide/02-find-replace.png) Find/replace bar with match highlight |
| ![Autocomplete](../../docs/screenshots/fleam-ide/03-autocomplete.png) Completion popup | ![Hover](../../docs/screenshots/fleam-ide/04-hover.png) Hover card |
| ![Diagnostics](../../docs/screenshots/fleam-ide/05-diagnostics.png) Compiler error inline | ![Problems](../../docs/screenshots/fleam-ide/05-problems-panel.png) Problems panel |
| ![Debugger](../../docs/screenshots/fleam-ide/06-debugger.png) Debug session stopped at a breakpoint | ![Run](../../docs/screenshots/fleam-ide/07-run.png) Run output in the console |
| ![Shortcuts](../../docs/screenshots/fleam-ide/08-shortcuts.png) Shortcuts overlay | |

## Design notes

- **One engine, two front ends.** `fleam_app.hp` owns all IDE state and exposes
  actions; the SDL3 window and the headless protocol are both thin layers over
  it, so tests drive the same code path the window does.
- **Self-contained LSP.** Rather than requiring a separate language server
  build for C+, the 321 KB IDE binary can act as its own LSP server
  (`{self} --lsp`) and delegates semantic work to `c+ check` on a temp copy
  next to the document, so error columns match the file on disk.
- **Debug builds with a map.** `c+ build --debug` currently emits no DWARF, so
  a debug session compiles the file to an object with `c+ build -c` and links
  it with the runtime archive and clang; that binary carries the debug info
  `lldb-dap` needs to resolve source lines and breakpoints.
- **Text rendering** uses SDL3's built-in 8x16 font, so the window has no font
  or asset loading step and the whole binary stays ~320 KB.
