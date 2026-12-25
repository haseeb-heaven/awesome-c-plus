# formula-cplus tests

Builds `games-3d/formula-cplus` (if needed) and runs the real binary:
`--selftest`, deterministic `--frames` snapshots, full `--auto race` reports for
all five circuits (20 finishers, ordered totals, plausible lap times), PPM
frame dump and the benchmark entry point.

```sh
python3 -m unittest discover -s tests/formula-cplus -v
```
