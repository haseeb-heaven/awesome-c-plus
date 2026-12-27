# cprof tests

End-to-end tests for `apps/cprof` — the sampling CPU profiler written in
Modern C+.

## Run

```sh
# from the repository root
python3 -m pytest tests/cprof -q
# or, without pytest
python3 -m unittest discover -s tests/cprof -v

# through the repo integration script
scripts/test-all.sh cprof
```

The suite builds `apps/cprof/bin/cprof` and `apps/cprof/bin/libcprof_agent.dylib`
with `apps/cprof/build.sh` when they are missing, then compiles the deterministic
CPU-burn fixture (`tests/cprof/fixtures/burn.cp`) with the C+ compiler
(`$CPLUS`, `~/.capy/work/cplus-sdk-0.4.0/bin/c+`, or `c+` on `PATH`). Zero
network access.

## What is covered

| Area | Details |
| --- | --- |
| CLI / golden output | `--help`, `--version`, `--selftest` (39 checks: aggregation invariants, folded stacks, call tree, JSON, SVG, sampling-spec parser, own Mach-O symbol table), usage errors exit 2 |
| Text report | `main`, `work_alpha`, `work_beta`, `burn_leaf_a`, `burn_leaf_b` appear; samples/interval line; 100.0% inclusive row; `--top N` limits rows |
| Symbols and aggregation | heavier `work_alpha` collects more inclusive samples than `work_beta`; every sample contributes exactly one exclusive count; inclusive/exclusive percentages; functions sorted by inclusive time |
| Call tree | `--tree` output shows `main → work_alpha → burn_leaf_a` nesting with percentages |
| JSON | `tool`, `version`, `program`, `duration_s`, `interval_ms`, `samples`, `functions`, recursive `call_tree`; target stdout moved to stderr so `--json` stdout is pure JSON |
| Folded stacks | `root;...;leaf count` lines, valid hex-free names, counts > 0, fixture functions present |
| SVG flame graph | `--flamegraph FILE` writes `<svg>` with frame rects, hover `<title>` sample counts, and the fixture function names |
| Sampling options | `--sampling 20ms` and `--sampling 50hz` both report a 20 ms interval; malformed specs are rejected |
| Duration | `--duration 0.4` stops a long-running fixture early and reports `stopped by --duration`; exit 0 |
| Raw samples | `--keep-samples FILE` keeps the agent output (`H cprof-agent`, `S <hex offsets>`) |
| Errors | unknown command, missing program, unknown option, missing option value → exit 2; non-existent program → non-zero with `cannot execute` |
| Release binary | `dist/cprof-macos-arm64` profiles the fixture when the agent library sits next to it |
