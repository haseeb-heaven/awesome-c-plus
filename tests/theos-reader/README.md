# theos-reader tests

```sh
python3 -m pytest tests/theos-reader/test_theos_reader.py -q
```

Builds `apps-desktop/theos-reader/build.sh`, runs the headless index/layout selftest (7 checks) on `samples/sample.txt`, validates `--stats` against the file on disk, checks `--chapters`, case-insensitive `--search` results, parses `--bench-scroll 5000` timings, and on macOS opens the reader window and sends Page Down through System Events. Zero network. Set `THEOS_SKIP_BUILD=1` to reuse an existing binary.
