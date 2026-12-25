# macos-launcher tests

```sh
python3 -m pytest tests/macos-launcher/test_macos_launcher.py -q
```

Builds `apps-desktop/macos-launcher/build.sh`, runs the deterministic ranking selftest (8 checks on a synthetic 9-app pool), checks `--count`/`--list` against the installed `/Applications`, asserts `--query chr --json` returns descending scores (and Google Chrome first when installed), checks word-boundary queries and no-match handling. On macOS it opens the panel with `--show calculator`, sends Return via System Events, and asserts `Calculator.app` was launched. Zero network. Set `LAUNCHER_SKIP_BUILD=1` to reuse an existing binary.
