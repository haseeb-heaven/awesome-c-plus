# pacman tests

End-to-end tests for `games/pacman` (Modern C+ port of floooh/pacman.c).

```sh
python3 -m unittest tests/pacman/test_pacman.py -v
```

Builds `games/pacman/bin/pacman` if needed (via `games/pacman/build.sh`),
then runs, with zero network access:

| Test | What it proves |
| --- | --- |
| `test_selftest` | the in-binary deterministic simulation passes all 35 checks: 244-pellet maze, ghost-house door, tunnel, attract -> READY -> round timing, wall collisions, cornering, pellet/energizer score, power-mode window, ghost personalities/targets, junction decisions + red zone, scatter/chase timer, speeds (normal/tunnel/frightened/eyes), ghost-house dot counters and force timer, frightened ghost eaten + eyes returning home, death/lives/GAME OVER/attract, level up, fruit, controls, determinism |
| `test_start_state_and_ghost_placement` | the real attract -> key -> prelude -> READY flow ends with Pac-Man at (112,212) facing left, 2 reserve lives, Blinky at (112,116) scatter, Pinky at the door, Inky/Clyde in the house |
| `test_pacman_cannot_walk_through_walls` | holding left from the start eats the 7 corridor dots and stops on the wall (x=52), stays there, and turns up at the junction |
| `test_power_mode_route_then_ghosts_recover` | a scripted arcade route to the energizer at (1,26): +50, ghosts 0/1 frightened at tick 470, no longer frightened after the 360-tick window |
| `test_restart_key_returns_to_attract` | R resets to the attract screen |
| `test_ghost_eaten_score_popup` | eating a frightened ghost scores 200, switches it to eyes and freezes 60 ticks |
| `test_death_and_lives` | ghost collision -> dying/dead freeze, one reserve life lost at round start, READY for the next Pac-Man at the start tile |
| `test_game_over_returns_to_attract` | the last Pac-Man ends in GAME OVER and the attract screen returns |
| `test_bench_reports_frames` | `--bench` reports a measured frame time |
| `test_wasm_module_and_native_parity` | `web/wasm/pacman.wasm` has the harness exports and, driven by `wasm_check.mjs` under Node with the same input script, produces the exact same 672x864 frame hash as the native binary |
| `test_browser_page_loads_and_plays` | serves `web/` on localhost and drives `web/index.html?app=pacman` in headless Chrome: 672x864 canvas, gameplay screen with maze + 4 ghost colours, yellow Pac-Man drawn, ArrowLeft moves him and eats pellets (skipped when Chrome/Node are missing) |
| `test_screenshots_present` | the committed screenshots under `docs/screenshots/pacman/` and `games/pacman/pacman-wasm.png` exist and are PNGs |

Helper scripts used by the tests:

* `wasm_check.mjs` - Node driver for the wasm module (same FNV-1a frame hash
  as native `--shot`).
* `browser_check.mjs` - headless Chrome (DevTools protocol, no npm packages)
  check of the showcase page.
