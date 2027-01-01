# web — C+ WebAssembly showcase

A single self-contained page that runs the C+ showcase in the browser:

| File | Role |
| --- | --- |
| `index.html` | dark UI, target picker, wiring (no external assets); `?app=<id>` deep-links a target |
| `showcase/` | click-to-play gallery of the showcase projects and the C+ example demos (`showcase/index.html`) |
| `game.js` | canvas harness for the games: loads the module, sends key bitmasks, blits `cp_fb()` RGBA pixels |
| `term.js` | terminal harness for the CLI apps: virtual file system, argv, stdin, captured stdout/stderr |
| `wasm/*.wasm` | the built modules (games and apps); `doom.wasm` is the DOOM Episode 1 engine |
| `wasm/doom1.wad` | shareware DOOM v1.9 WAD fetched by the page for `?app=doom` (4,196,020 bytes, MD5 `f0cefca49926d00903cf57551d901abe`) |
| `wasm/bundle.js` | base64 of the same modules so the page also works from `file://` (DOOM needs HTTP for its WAD fetch) |
| `wasm_shim/` | freestanding mini-libc (allocator, printf, math, virtual FS, C+ runtime hooks) + game entry wrappers |
| `build-wasm.sh` | rebuilds everything: `c+ --emit-c` → `clang --target=wasm32 -nostdlib` |

Games export `cp_init()`, `cp_reset()`, `cp_frame(dt, held, pressed)`,
`cp_fb()`, `cp_w()`, `cp_h()`, `cp_hash()`, and optionally `cp_sound()` (a
pending WebAudio event id). The canvas harness adds keyboard, swipe and
on-screen D-pad controls (`web/game.js`); modules that export
`cp_pointer(x, y, down)` instead get pointer hover and click in canvas pixel
space (and skip the D-pad/swipe layer). Games built from shared cores
(snake, maze-3d, retro-maze-3d, pacman, tic-tac-toe) lower `src/core.cp`
through `web/wasm_shim/flatten_hp.py`, which inlines `.hp` headers before
`c+ --emit-c` because c+ deletes its temporary lowered headers.

`tic-tac-toe` (`web/wasm/tic-tac-toe.wasm`, `?app=tic-tac-toe`) is the GUI
board game from `apps/tic-tac-toe`: the same `src/game.hp` core as the SDL3
window renders the drawn board, animated X/O strokes, hover highlight,
minimax AI, scoreboard and difficulty selector to the canvas. Mouse clicks
reach `cp_pointer(x, y, down)`; the arrow keys, Enter, R and 1/2/3 go through
the shared key bitmask.

`doom-cplus` (`web/wasm/doom.wasm`, `?app=doom`) wraps the pure engine
`games/doom-cplus/src/doom_engine.cp` in `games/doom-cplus/wasm/doom_wasm.cp`:
the page writes shareware `web/wasm/doom1.wad` into `cp_wad_ptr()` and calls
`cp_load_wad()`, `cp_frame(dt, held, pressed)` steps the engine at 35 Hz, and
`cp_audio_ptr()` / `cp_audio_frames()` feed the FM-synth stereo stream to
WebAudio. Controls: WASD/arrows move, `Ctrl`/`Enter` fire/confirm, `Space`
use, `Tab` automap.

`neon-breakout` (`web/wasm/neon-breakout.wasm`, `?app=neon-breakout`),
`sky-dash` (`?app=sky-dash`), `super-goose` (`?app=super-goose`) and
`voxel-runner` (`?app=voxel-runner`) are the four awesome-goose ports. Each
build wraps the same `src/game.hp` core the SDL3 binary uses (no SDL3):
`games/<game>/wasm/<game>_core.cp` owns the game state and framebuffer and
`<game>_wasm.cp` exports the `cp_*` API. `voxel-runner` has no GL context in
WebAssembly, so its `SoftRenderer` core rasterises the same indexed
`Mesh::build_scene()` batch with the same view-projection matrix,
directional/hemisphere lighting, distance fog, back-face culling and depth
test, then blends `src/hud.hp`'s `Hud` over the scene. Sound ids play through `web/game.js` per-game tone maps.

`cgimp` (`web/wasm/cgimp.wasm`, `?app=cgimp`) is the raster image editor from
`apps/cgimp`: `apps/cgimp/wasm/cgimp_core.cp` includes the same `cgimp_doc.hp`
core as the native SDL3 build (layers, selection masks, brush/fill engine,
filters, geometry, undo/redo) and `cgimp_wasm.cp` exports the editor API
(`cp_load_rgba`, `cp_begin_stroke`/`cp_stroke_to`/`cp_end_stroke`,
`cp_rect_select`, `cp_lasso_*`, `cp_fill_at`, `cp_apply_filter`, `cp_crop`,
`cp_add_layer`, `cp_undo`/`cp_redo`, `cp_fb`/`cp_w`/`cp_h`). `web/cgimp.js`
draws the browser toolbar and canvas from those RGBA buffers; the sample
landscape is bundled as a data URL in `web/cgimp-sample.js` so the page works
from `file://`. PNG export uses the browser's PNG encoder.

`code-editor` (`web/wasm/code-editor.wasm`, `?app=code-editor`) is the GTK4
editor from `apps/code-editor`: `wasm/editor_core.cp` compiles the same
`src/editor_core.hp` core as the native window (TextBuffer with a lazy line
index, grouped UndoHistory, literal TextSearch, LanguageMap and the line
SyntaxHighlighter) and `wasm/editor_wasm.c` exports the `cp_*` API
(`cp_new_doc`, `cp_insert`/`cp_erase`/`cp_replace`, `cp_undo`/`cp_redo`,
`cp_find`/`cp_find_back`/`cp_count`/`cp_replace_all`, `cp_line_of`/`cp_col_of`/
`cp_offset_at`, `cp_render`). `web/code-editor.js` paints the rows the core
returns on a canvas with line numbers, caret, selection and match band, and
owns the tabs, find/replace bar, go-to-line bar, theme toggle, Open file
picker and Save-to-download.

The Goose GUI apps `calculator`, `pomodoro`, `e-journal` and `pixel-studio`
(`web/wasm/<id>.wasm`, `?app=<id>`) are the same `apps/<id>/src/main.cp`
sources and shared `apps/common/cui.hp` toolkit as the desktop SDL3 binaries.
`web/wasm_shim/sdl3inc/SDL3/SDL.h` + `sdl3_wasm.c` implement the SDL3 calls the
toolkit uses on top of an RGBA software framebuffer, an event queue fed by
`cp_pointer(x, y, state)` / `cp_key(code, mods, down)` / `cp_text(utf8, len)`,
and a stub audio stream that raises `cp_sound()`. The wasm build embeds the
Barlow font (`wasm_shim/fonts/Barlow-Regular.ttf`, SIL OFL) because there is no
system font directory in the browser, and links the SDK's `stb_impl.c` for the
glyph atlas and real PNG export. Each `apps/<id>/wasm/<name>_wasm.c` wrapper
renames the app's `main()` away, reuses its state setup and `ui_run()`, and
exports `cp_init/cp_frame/cp_fb/cp_w/cp_h/cp_hash/cp_pointer/cp_key/cp_text/`
`cp_sound/cp_state`; `web/cui.js` blits the framebuffer to a canvas, forwards
mouse and keyboard events, downloads exported PNG/PPM files from the virtual
FS, and keeps the e-journal database in localStorage.

CLI apps export the harness API
(`shim_reset`, `shim_vfs_put`, `shim_set_argv`, `shim_set_stdin`, `shim_run`,
`shim_out_ptr/len`, `shim_err_ptr/len`, `shim_out_clear`) on top of their
lowered `main()`. `term.js` renders output that carries ANSI escapes (SGR
truecolor and cursor addressing) as a styled screen grid instead of raw codes,
so colourised reports and full-screen TUI dumps read properly.

`devbox` (`web/wasm/devbox.wasm`, `?app=devbox`) runs the Goose devbox CLI in
the terminal: UUIDv4/UUIDv7, passwords, Base64, the 64-bit Goose hash, file
statistics on the virtual file system, `demo` and `--test`. The shim provides
`getentropy()` (a page-clock-seeded splitmix64 stream) and a realtime
`clock_gettime()` epoch base, so UUIDv7 timestamps are real.

`sysbench` (`web/wasm/sysbench.wasm`, `?app=sysbench`) runs the benchmark
suite's actual timing loops in wasm: prime sieve, Mandelbrot, quicksort and
memory hash, with the ANSI bar report or `--json` (`--quick` for the small
sizes, `--test` for the self-checks).

`sysmon` (`web/wasm/sysmon.wasm`, `?app=sysmon`) is the system monitor TUI.
The wasm sandbox has no kernel, `/proc` or `sysctl`, so
`apps/sysmon/src/sysmon.cp` (`SystemProbe`) has a `__wasm32__` probe backend that reports
a simulated 4-core `wasm-sandbox` machine whose load, memory, disk and process
numbers evolve every sample (labelled as simulated on the page); the same
`SysmonView::draw()` / `MonState::handle_key()` TUI code renders it. `apps/sysmon/wasm/sysmon_wasm.c`
keeps the CLI shim and adds `cp_tui_open(w, h)`, `cp_tui_frame(dt_ms)`,
`cp_tui_key(key)` and `cp_tui_close()`, which `web/sysmon.js` drives at 1 Hz
for the Live TUI tab (theme `t`, sort `m`/`c`/`i`, arrows, pause `p`, rate
`+`/`-`, resample `r`). The terminal tab runs `sysmon --once`,
`sysmon --ansi-dump` (rendered by term.js' ANSI screen grid) and
`sysmon --test`.

`formula` is the 3D Formula Blood port (`games/formula-cplus`). Its wasm build
lives in `games/formula-cplus/wasm/`: `formula_core.cp` includes the same
`src/ui.hp` game tree as the desktop binary (no SDL3 window/audio layer) and
`formula_wasm.cp` is the canvas wrapper. Its header tree is too large for the
`flatten_hp.py` → `--emit-c` path (the C+ frontend traps on that flattened
file), so `build-wasm.sh` lowers it with `c+ -E` and
`web/wasm_shim/extract_lowered.py` keeps the lowered C+ body (dropping the
host libc headers in favour of this shim). It exports `cp_mode()` and
`cp_speed()` alongside the standard game API so the page HUD can show the race
state and speed. The browser replacement for SDL3: keyboard bitmasks become
the game's native `Pad` (W/S/↑/↓ throttle and brake, A/D/←/→ steer, Shift ERS
boost, C camera, P pit call, R reset, F assists, Esc pause/back, Enter
confirm), and the 960x540 software framebuffer is blitted to the canvas.
Audio (SDL3 stream) is native-only.

```sh
open index.html                      # from disk
python3 -m http.server 8000          # or serve this folder
./build-wasm.sh                      # rebuild after a C+ source change
./build-wasm.sh snake pacman         # rebuild selected targets
node ../tests/wasm/smoke.mjs         # instantiate every module and render frames
node ../tests/wasm/tools_browser.mjs # headless Chrome: devbox/sysbench/sysmon pages
```

The build script uses the C+ 0.4.0-alpha compiler (`c+ <src> --emit-c`, no
`build` subcommand) and looks for it at
`~/.capy/work/cplus-sdk-0.4.0/bin/c+` unless `CPLUS_BIN` is set.

## Showcase gallery

`web/showcase/index.html` is the single gallery for the showcase: each project
here gets a card, and projects with a `wasm` id open `../index.html?app=<id>`
(run in the browser); the rest are marked native-only with their run command.
The C+ example demos carried over from the c-plus site link to the c-plus WASM
playground. Regenerate its manifest with:

```sh
python3 web/showcase/generate_showcase.py
node tests/showcase/test_showcase.mjs
```
