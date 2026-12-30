# WebAssembly tests

Checks the browser/WASM targets of the showcase:

- every `web/wasm/*.wasm` exists, starts with the wasm magic (`\0asm`), is
  non-trivial in size and exports the symbols the web harness calls
  (games: `cp_init`, `cp_reset`, `cp_frame`, `cp_fb`, `cp_w`, `cp_h`,
  `cp_hash`; apps: `shim_reset`, `shim_vfs_put`, `shim_set_argv`,
  `shim_set_stdin`, `shim_run`, output/stderr getters),
- `web/index.html`, `web/game.js`, `web/term.js`, `web/wasm/bundle.js` exist
  and the page uses only relative paths,
- `web/build-wasm.sh` lowers Modern C+ (`c+ --emit-c`) and targets wasm32
  without emscripten,
- when `node` is on PATH, `smoke.mjs` instantiates every module, renders game
  frames for formula, snake, maze-3d, retro-maze-3d, pacman and
  tic-tac-toe (distinct pixels, advancing framebuffer hash, audio events;
  tic-tac-toe also exercises `cp_pointer`, the difficulty selector and the
  keyboard cursor) and runs real CLI commands (`uq convert`,
  `cpython --json`, `cplusdb shell`, `mu --mock`, `cpip verify`), and drives
  the cgimp image-editor wasm module (load RGBA, brush/pencil strokes, rect +
  lasso selection, masked fill, flood fill, all filters, layers, undo/redo,
  crop, composite output). It also runs the three Goose CLI/TUI ports: devbox
  (`uuid` v4/v7, `pass`, `b64`, `hash`, `stats` on the virtual FS, `--test`),
  sysbench (`--quick --json`, the ANSI text report, `--test`) and sysmon
  (`--once`, `--ansi-dump` frame, `--test`, the non-TTY error path, and the
  `cp_tui_open`/`cp_tui_frame`/`cp_tui_key` live-frame API including a
  theme/sort key change).
- when Chrome/Chromium is installed, `cgimp_browser.mjs` opens
  `web/index.html?app=cgimp` through the Chrome DevTools Protocol (no npm
  packages), dispatches real pointer events for a brush stroke, rect/lasso
  selection, fill, grayscale, undo/redo, crop and PNG export, and checks that
  each one changes pixels; the test is skipped when no Chrome is available.
- `tools_browser.mjs` opens `?app=devbox`, `?app=sysbench` and `?app=sysmon`
  in headless Chrome: types real commands into the terminal harness and checks
  the output (coloured ANSI rows), drives sysmon's live TUI (ANSI grid, 1 Hz
  telemetry refresh, theme/sort keys) and its `--once` / `--ansi-dump`
  terminal modes.
- `smoke.mjs` also drives the cody code-editor module (open a document, insert,
  text round-trip, undo/redo, delete, `cp_render` rows + highlight styles, find
  / count / regex, line comment, indent detection, bracket matching, second
  document, close), and `cody_browser.mjs` opens `web/index.html?app=cody` in
  headless Chrome: it types into the editor with real key events (buffer +
  canvas change), uses the find bar (count, selection, next, regex), toggles a
  line comment and undoes it with Cmd+Z, switches tabs and checks the indent
  and bracket exports of the shared core.

- `smoke.mjs` drives the four awesome-goose game ports (neon-breakout,
  sky-dash, super-goose, voxel-runner): launch, score, sounds, world
  selection, the voxel-runner 3D craft and R-reset, and `games_browser.mjs`
  opens `web/index.html?app=<id>` for each one in headless Chrome, checking
  the canvas size, drawn pixels, frame advancement and keyboard input.

```sh
python3 -m unittest tests/wasm/test_wasm.py -v
node tests/wasm/smoke.mjs            # the node half on its own
node tests/wasm/cgimp_browser.mjs    # headless Chrome/CDP cgimp smoke
node tests/wasm/cody_browser.mjs    # headless Chrome/CDP cody smoke (2nd arg: screenshot path)
node tests/wasm/tools_browser.mjs   # headless Chrome/CDP devbox/sysbench/sysmon smoke
node tests/wasm/games_browser.mjs   # headless Chrome/CDP smoke for the four Goose games
```

Rebuild the modules first if the C+ sources changed:

```sh
web/build-wasm.sh
```
