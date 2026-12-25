# red-browser tests

```sh
python3 -m pytest tests/red-browser/test_red_browser.py -q
```

Builds `apps-desktop/red-browser/build.sh`, runs `--selftest` (8 URL/start-page checks), exercises `--normalize`, `--dump-startpage` and `--version`, and on macOS launches the window on the local `samples/home.html` file, waits for the window via the CoreGraphics window list, and asserts idle CPU stays low. Zero network (the GUI test never leaves localhost). Set `RED_BROWSER_SKIP_BUILD=1` to reuse an existing binary.
