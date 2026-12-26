# tic-tac-toe benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release
binary (`c+ build --release --no-werror`, Modern C+ only), headless mode
`--bench N` for the AI and 300 fixed 1/60 s frames for the renderer. Both
timings are CPU `clock()` inside the binary, so process start-up is excluded.
Run `python3 benchmarks/tic-tac-toe/bench.py` to reproduce.

| Impossible-AI games | Moves played | AI total | Per game | Render frames | Render total | Render rate |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10 | 65 | 16.856 ms | 1,685.6 µs | 300 | 3,459.482 ms | 86.7 fps |
| 50 | 343 | 87.252 ms | 1,745.0 µs | 300 | 3,409.405 ms | 88.0 fps |
| 200 | 1,392 | 356.023 ms | 1,780.1 µs | 300 | 3,476.242 ms | 86.3 fps |

Each game is a seeded random player (X) against the perfect minimax AI (O),
which recomputes the full minimax tree for every move. A game costs about
1.7 ms of AI time, and the 920×660 software renderer — gradient background,
analytically anti-aliased rounded panels, SDF-capsule X/O strokes, hover and
winning-line highlights — runs at ~86–88 fps (≈11.5 ms per frame).

## Perfect-play proof

`--selftest` exhaustively enumerates every line the player can play against
the deterministic Impossible AI:

| Terminal games | O wins | Draws | Player (X) wins | Minimax nodes visited |
| ---: | ---: | ---: | ---: | ---: |
| 569 | 386 | 183 | 0 | 635,884 |

`player_wins = 0` over all 569 reachable terminal games is the minimax
correctness proof: Impossible never loses.

No external baseline is quoted: the previous version of this project was a
terminal CLI with no benchmark, and no comparable C+ tic-tac-toe baseline
exists in this repository, so the numbers above are the project's own measured
cost.
