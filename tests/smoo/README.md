# smoo tests

```sh
python3 -m pytest tests/smoo/test_smoo.py -q
```

Builds `apps-desktop/smoo/build.sh` (clang + C+), runs the headless piece-table selftest (`--selftest`, 11 checks), checks the release binary at `dist/smoo/smoo-macos-arm64`, and on macOS launches the AppKit window on a temp copy of `samples/welcome.txt` and asserts the window title via System Events. Zero network. Set `SMOO_SKIP_BUILD=1` to reuse an existing binary.
