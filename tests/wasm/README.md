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
  frames for last-drop, formula, snake, maze-3d, retro-maze-3d, pacman and
  tic-tac-toe (distinct pixels, advancing framebuffer hash, audio events;
  tic-tac-toe also exercises `cp_pointer`, the difficulty selector and the
  keyboard cursor) and runs real CLI commands (`uq convert`,
  `python-parser --json`, `cplusdb shell`, `mu --mock`, `cpip verify`).

```sh
python3 -m unittest tests/wasm/test_wasm.py -v
node tests/wasm/smoke.mjs            # the node half on its own
```

Rebuild the modules first if the C+ sources changed:

```sh
web/build-wasm.sh
```
