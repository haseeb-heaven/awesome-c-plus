# tic-tac-toe

Tic-tac-toe in Modern C+ as a real **GUI game**: an SDL3 desktop window on
macOS/Linux/Windows and a canvas app in the browser (`web/index.html?app=tic-tac-toe`).
The same `src/game.hp` core drives both — rules, deterministic AI, and the
software renderer that draws the board, animations and UI.

![tic-tac-toe window after a win: gold winning line through three X marks, score 1 / 0 / 0](../../docs/screenshots/tic-tac-toe/tic-tac-toe-gui.png)

![tic-tac-toe board mid-game with mouse hover highlight on an empty cell](../../docs/screenshots/tic-tac-toe/tic-tac-toe-hover.png)

![tic-tac-toe running in the browser showcase at web/index.html?app=tic-tac-toe](../../docs/screenshots/tic-tac-toe/tic-tac-toe-browser.png)

You are **X**, the computer is **O**. The draw opens with an empty 3×3 board
(crisp grid lines, rounded X and O strokes that draw themselves in over
0.28 s), a sidebar with score cards, a live turn/result indicator, the
difficulty selector and a New Game button.

## At a glance

- **Drawn board** — 920×660 software framebuffer, anti-aliased rounded UI
  panels, SDF-stroke X and O marks (capsule / ring) that animate in.
- **Mouse + keyboard** — hover highlight and click-to-play on every cell and
  button; arrows move a keyboard cursor, Enter places X, R starts a new game,
  1/2/3 pick the difficulty.
- **Deterministic AI** — seeded LCG (never `rand()`), three levels:
  - **Easy** — uniform random free cell.
  - **Medium** — takes an immediate win, blocks your immediate win, else random.
  - **Impossible** — full minimax (perfect play). `--selftest` proves it never
    loses: 0 player wins over all 569 reachable terminal games.
- **Win / draw detection** — the winning line is drawn in glowing gold through
  the three marks and the winning cells get a halo.
- **Scoreboard** — wins / draws / losses accumulate across rounds in the
  session; the round counter increments each new board.
- **New Game** — the button (or `R`) clears the board and resets the score.
- **Sound cues** — placement, win, loss and draw events are queued as ids for
  the browser WebAudio harness (native play is silent).

## Controls

| Input | Action |
| --- | --- |
| Mouse hover | highlight the cell under the pointer |
| Mouse click | place X in that cell; after a round ends, click the board for the next round |
| `←` `↑` `→` `↓` | move the keyboard cursor (wraps around the 3×3 grid) |
| `Enter` / `Space` | place X at the cursor; after a round ends, start the next round |
| `1` / `2` / `3` | select Easy / Medium / Impossible (starts a new board) |
| `R` or **New Game** button | clear the board, reset wins/draws/losses |
| `Esc` | quit the window |

## Build and run

Requires the C+ compiler (v0.3.3-alpha) and SDL3 (`brew install sdl3` on
macOS; `apt-get install libsdl3-dev` on Linux).

```sh
./build.sh              # release build -> bin/tic-tac-toe (+ dist/tic-tac-toe-macos-arm64)
./bin/tic-tac-toe       # opens the SDL3 window
```

Headless modes (no window needed):

```sh
./bin/tic-tac-toe --selftest
./bin/tic-tac-toe --frames 200
./bin/tic-tac-toe --frames 6 --scenario win --shot win.ppm
./bin/tic-tac-toe --bench 50
```

**Windows:** `build.ps1` builds with the C+ compiler and the SDL3 VC SDK
(`SDL3_DIR`); see [docs/BUILDING.md](../../docs/BUILDING.md).

## Browser build (WebAssembly)

`web/wasm/tic-tac-toe.wasm` is compiled from the same `src/game.hp` via
`src/core.cp` and `wasm/ttt_wasm.cp` (`web/build-wasm.sh tic-tac-toe`). It
exports the standard canvas game API (`cp_init`, `cp_reset`, `cp_frame`,
`cp_fb`, `cp_w`, `cp_h`, `cp_hash`, `cp_sound`) plus
`cp_pointer(x, y, down)` for hover and click, and state getters
(`cp_state`, `cp_wins`, `cp_draws`, `cp_losses`, `cp_difficulty`). Open
`web/index.html?app=tic-tac-toe` — `web/game.js` converts pointer events to
canvas pixels and forwards them to `cp_pointer`; keyboard input uses the shared
key bitmask (arrows, Enter/Space, R, 1/2/3). The terminal version was removed.

## Tests

```sh
python3 -m unittest discover -s tests/tic-tac-toe -v
```

`--selftest` covers all 8 winning lines for X and O, draw detection, the
exhaustive minimax proof, Medium win/block, seeded Easy determinism, the
win/loss/draw scoring flows and renderer animation. The Python suite also
checks deterministic `--frames`, the `win|lose|draw|mid` scenarios, real
920×660 PPM `--shot` output (including gold winning-line pixels) and the
`--bench` line. See [tests/tic-tac-toe/README.md](../../tests/tic-tac-toe/README.md).
The WebAssembly module is covered by `tests/wasm/test_wasm.py` and
`tests/wasm/smoke.mjs`.

## Benchmark

Measured on this Apple Silicon MacBook Pro (arm64), release build, headless
`--bench N` (CPU `clock()` inside the binary):

| Impossible-AI games | Moves | AI total | Per game | Render frames | Render rate |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 10 | 65 | 16.856 ms | 1,685.6 µs | 300 | 86.7 fps |
| 50 | 343 | 87.252 ms | 1,745.0 µs | 300 | 88.0 fps |
| 200 | 1,392 | 356.023 ms | 1,780.1 µs | 300 | 86.3 fps |

Full method, the exhaustive minimax proof table and notes:
[benchmarks/tic-tac-toe/results.md](../../benchmarks/tic-tac-toe/results.md)
(reproduce with `python3 benchmarks/tic-tac-toe/bench.py`).

## Files

| File | Role |
| --- | --- |
| `src/game.hp` | rules, deterministic AI (minimax), game state, software UI renderer |
| `src/main.cp` | SDL3 window loop, mouse polling, `--selftest`, `--frames`, `--shot`, `--bench` |
| `src/core.cp` | headless wasm facade over `game.hp` |
| `wasm/ttt_wasm.cp` | wasm exports (`cp_*` + `cp_pointer`) |
| `build.sh` / `build.ps1` | native builds (SDL3) |
| `dist/tic-tac-toe-macos-arm64` | release binary |
