# uq benchmark results

Measured on this machine: arm64, macOS 27.2.1, Python 3.15.3, C+ 0.3.3-alpha release build.

## Setup

- Input: generated JSON file `13.00 MB` — an object with `60000` records, each with
  an int, string, bool, float, a 3-element string array, a 3-element numeric array and a nested
  object. Generated deterministically by `benchmarks/uq/bench.py`.
- `convert`: `uq convert --from json --to json --compact <in>` vs a Python script that does
  `json.load(open(<in>))` and `json.dump(data, f, separators=(",", ":"))` (stdlib C scanner).
  Both parse the whole document into a tree and serialize it back; the test asserts the two
  outputs are equal JSON documents.
- `get`: `uq get records[30000].payload --raw <in>` (parse + one lookup) vs a Python script that
  loads the file and prints the same field.
- Each cell is the best (minimum) of 5 runs after one warm-up; medians are in
  parentheses. Both processes are started fresh per run, so start-up cost is included.

## Results

| Workload | uq (C+) best | uq median | python3 json best | python3 median | Python / uq |
| --- | ---: | ---: | ---: | ---: | ---: |
| convert json → json (compact) | 727.7 ms | 728.3 ms | 970.8 ms | 1008.3 ms | **1.33x** |
| get records[30000].payload | 368.5 ms | 374.2 ms | 311.5 ms | 313.5 ms | **0.85x** |

Interpretation: a ratio above 1.0x means uq took less time than python3 json (a speedup), below
1.0x means CPython's C-implemented `json` scanner was faster. Measured here: full-file
convert is **1.33x** (uq vs python) and the single-field `get` is
**0.85x**. uq parses into an arena-allocated node tree with a single free-less
parse pass; CPython's `json` is a C extension inside the interpreter, so performance is
comparable either way depending on the input shape. uq's value is breadth (four formats, one
tree, one dependency-free binary) more than beating CPython on its home turf.

Reproduce: `python3 benchmarks/uq/bench.py --write`
