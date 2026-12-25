# web — C+ WebAssembly showcase

A single self-contained page that runs the C+ showcase in the browser:

| File | Role |
| --- | --- |
| `index.html` | dark UI, target picker, wiring (no external assets); `?app=<id>` deep-links a target |
| `showcase/` | click-to-play gallery of the showcase projects and the C+ example demos (`showcase/index.html`) |
| `game.js` | canvas harness for the games: loads the module, sends key bitmasks, blits `cp_fb()` RGBA pixels |
| `term.js` | terminal harness for the CLI apps: virtual file system, argv, stdin, captured stdout/stderr |
| `wasm/*.wasm` | the built modules (games and apps) |
| `wasm/bundle.js` | base64 of the same modules so the page also works from `file://` |
| `wasm_shim/` | freestanding mini-libc (allocator, printf, math, virtual FS, C+ runtime hooks) + game entry wrappers |
| `build-wasm.sh` | rebuilds everything: `c+ --emit-c` → `clang --target=wasm32 -nostdlib` |

Games export `cp_init()`, `cp_reset()`, `cp_frame(dt, held, pressed)`,
`cp_fb()`, `cp_w()`, `cp_h()`, `cp_hash()`, and optionally `cp_sound()` (a
pending WebAudio event id). The canvas harness adds keyboard, swipe and
on-screen D-pad controls (`web/game.js`). Games built from shared cores
(snake, maze-3d, retro-maze-3d, pacman) lower `src/core.cp` through
`web/wasm_shim/flatten_hp.py`, which inlines `.hp` headers before `c+ --emit-c`
because c+ deletes its temporary lowered headers. CLI apps export the harness API
(`shim_reset`, `shim_vfs_put`, `shim_set_argv`, `shim_set_stdin`, `shim_run`,
`shim_out_ptr/len`, `shim_err_ptr/len`) on top of their lowered `main()`.

```sh
open index.html                      # from disk
python3 -m http.server 8000          # or serve this folder
./build-wasm.sh                      # rebuild after a C+ source change
./build-wasm.sh snake pacman         # rebuild selected targets
node ../tests/wasm/smoke.mjs         # instantiate every module and render frames
```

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
