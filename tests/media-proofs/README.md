# media-proofs tests

```sh
python3 -m unittest tests/media-proofs/test_media_proofs.py -v
```

Builds `bin/` through the project's `build.sh` and runs every built proof app,
asserting its machine-readable proof line. Targets whose system dependency is
missing (for example FFmpeg or SDL3) are skipped by the build and test.
