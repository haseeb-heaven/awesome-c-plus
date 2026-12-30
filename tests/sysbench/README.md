# sysbench tests

End-to-end tests for the Modern C+ `sysbench` port of Goose sysbench.

```sh
python3 -m pytest tests/sysbench -q
```

`test_sysbench.py` builds `apps/sysbench/bin/sysbench` through `apps/sysbench/build.sh` when it is
missing, then verifies:

- exact `--help` text and `--test` self-test output
- `--quick --json` and full `--json` schema, workload names, units and positive rates
- text report layout for `--quick --no-color` (title, header, four workloads, 18-cell Unicode
  bars, total elapsed line, invariant line)
- ANSI color codes in the default colored report
- flag combinations (`-q --json`, `--no-color --json`)
- optional differential shape comparison against the Goose original when it is present at
  `~/.capy/work/goose-bins/sysbench-macos-arm64`
