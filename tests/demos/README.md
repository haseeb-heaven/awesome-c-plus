# demos tests

End-to-end tests for every C+ language demo in [`demos/`](../../demos/README.md).

```bash
python3 -m pytest tests/demos -q
# or without pytest:
python3 -m unittest discover -s tests/demos -t tests/demos -p 'test_*.py' -v
```

The suite builds all 16 demos with `demos/build.sh --release` (honoring
`$CPLUS`), checks that `dist/demos/*-macos-arm64` exist on Apple Silicon,
runs every demo binary and asserts its real output.  Demo `B_bounds`
intentionally performs an out-of-bounds read: the test asserts that it
aborts with the C+ runtime bounds diagnostic and never reaches the line
after the bad access.  Two harness tests run `run_all.sh` / `run_demos.sh`
and one checks that a constant out-of-bounds index is rejected at compile
time.
