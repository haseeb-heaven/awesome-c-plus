# tic-tac-toe tests

Builds `apps/tic-tac-toe` (if needed) and runs the real binary end to end:

- `--selftest`: all 8 winning lines for X and O, draw detection, an exhaustive
  proof that the Impossible minimax AI never loses over every player line
  (`player_wins=0`), Medium takes wins and blocks threats, seeded Easy is
  deterministic and never picks an occupied cell, win/loss/draw scoring flows,
  and the renderer produces an advancing opaque frame.
- `--frames N`: deterministic headless play (hash changes as strokes animate,
  distinct colours, state and score line).
- `--scenario win|lose|draw|mid`: fixed boards for the winning-line highlight
  and score cards.
- `--shot FILE`: a real 920×660 PPM frame; the win scenario is checked for the
  gold winning line, cyan X and coral O pixels.
- `--bench N`: AI + renderer timing line.

The WebAssembly canvas module is covered by `tests/wasm/test_wasm.py` and
`tests/wasm/smoke.mjs` (it exports the standard game API plus
`cp_pointer(x, y, down)`).

```sh
python3 -m unittest discover -s tests/tic-tac-toe -v
```
