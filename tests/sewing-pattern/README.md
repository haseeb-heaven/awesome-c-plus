# sewing-pattern tests

```sh
python3 -m pytest tests/sewing-pattern/test_sewing_pattern.py -q
```

Builds `apps-desktop/sewing-pattern/build.sh`, runs the 10-check physics/export selftest, asserts `--steps` stats and determinism (identical checksum), validates SVG/JSON export structure (384 particles, 1,418 constraints, 3 handles), checks custom mesh sizes and `--bench` throughput. On macOS it launches the GUI with `--warm 60`, sends `G` (gust) then `S` (export) via System Events and asserts `~/sewing-pattern-out/sewing-pattern.svg` and `.json` are written. Zero network. Set `SEWING_SKIP_BUILD=1` to reuse an existing binary.
