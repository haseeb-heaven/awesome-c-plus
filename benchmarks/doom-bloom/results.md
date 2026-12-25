# doom-bloom benchmark results

`python3 benchmarks/doom-bloom/bench.py` runs the deterministic proof engine
headless with `--steps 600` and reports tics/sec (the engine's own fixed-step
timing). The simulation cannot run without the shareware `doom1.wad` v1.9
(user-supplied, not committed); the script prints an explicit skip when it is
absent instead of fabricating a number.

The c-plus repository recorded the same engine's proof on 2026-12-24:
`DOOM_CPLUS proof tics=1000 ... ms=880.29 tps=1136.0` and
`DOOM_CPLUS_TEST cases=15 pass=15 fail=0`.
