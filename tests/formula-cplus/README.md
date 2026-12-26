# formula-cplus tests

Builds `games/formula-cplus` if needed and drives the real binary end-to-end.
There is no network and no mocks: every assertion comes from the compiled game.

| Test | What it proves |
| --- | --- |
| `test_selftest_proves_the_game` | `--selftest`: five distinct B L O O D circuits, 20 cars finish deterministic laps, positions 1..20, tyre wear slows the car, a pit stop costs time, the championship adds up to 505 points over 5 rounds, and all five circuits render distinct frames |
| `test_five_circuit_layouts_b_and_deterministic_frames` | `--frames` is deterministic, names/letters/lengths match (Bastion B 3650 m, Lionheart L 5800 m, Obsidian Bay O 4950 m, Oldwood O 6900 m, Dominion D 5600 m) and each circuit renders differently |
| `test_auto_race_reports_20_cars_on_every_circuit` | `--auto race` on all five circuits: 20 cars, 10 teams, ordered finish times, plausible lap times |
| `test_auto_race_is_deterministic` | Two seeded races produce identical cars and times |
| `test_championship_five_rounds` | `--championship` runs 5 rounds, awards 101 points per round (505 total) and names the points leader champion |
| `test_ppm_frame_and_garage_screen` | `--ppm` writes a 960x540 24-bit PPM for the race and for the garage menu |
| `test_garage_showroom_and_title` | `--screen garage` renders the 3D showroom behind the menu for every circuit (all five cards differ, >150 colours) and `--screen title` renders its own frame |
| `test_wasm_build_is_present` | `web/wasm/formula.wasm` and `bundle.js` ship the same game; the showroom and the browser start-request path are present |
| `test_bench` | `--bench` reports fps, render ms and physics ms |
| `test_modern_cplus_only` | default compiler mode (no `--legacy-c`), SDL3 `Stage`, `Audio` and `TriMesh` classes with `drop()`, the original's ten teams and five circuits |
| `test_windowed_mode_dummy_video` | The real SDL3 windowed loop presents frames and writes a screenshot under `SDL_VIDEODRIVER=dummy` |

```sh
python3 -m unittest discover -s tests/formula-cplus -v
```
