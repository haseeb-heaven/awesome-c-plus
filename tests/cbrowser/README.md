# cbrowser tests

```sh
python3 -m pytest tests/cbrowser/test_cbrowser.py -q
```

Builds `apps/cbrowser/build.sh` and exercises the CLI: `--selftest` (18 URL,
start-page, bookmarks-JSON and per-site zoom checks), `--normalize`,
`--dump-startpage`, `--version`, bookmark add/list/remove/toggle through
`--state-dir`, and zoom set/get/clamp through `--state-dir`. On macOS it also
launches the window on the local `samples/home.html` file, waits for the window
via the CoreGraphics window list and asserts idle CPU stays low. Zero network
(the GUI test never leaves localhost). Set `CBROWSER_SKIP_BUILD=1` to reuse an
existing binary.
