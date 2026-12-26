# smoo tests

```sh
python3 -m pytest tests/smoo/test_smoo.py -q
```

Zero network. `setUpModule` builds `apps/smoo/build.sh` (C+ + SDL3 +
CoreText shim on macOS) unless the binary exists and `SMOO_SKIP_BUILD=1`.

What runs:

* **`SmooSelftest`** — `smoo --selftest`; 95 checks inside the headless
  core: piece-table insert/delete/replace, multi-level grouped undo/redo,
  redo invalidation, line index maintenance, 150 KB add-buffer spill,
  find/replace (forward, backward, wrap, case, index/total, replace-all as
  one undo step), EOL detection/normalisation/CRLF write-back, syntax
  classification for all six languages with carry states, workspace tree
  and recent files. Also runs the release binary at `dist/smoo-macos-arm64`.
* **`SmooCli`** — `--version`, `--help`, `--tree` (nested), `--stats`,
  `--lang`, `--classify` (exact per-character style strings for C and
  Python, block-comment carry state), `--grep`, `--bench` JSON keys and
  bounds.
* **`SmooGui`** (macOS) — launches the SDL3 window on a temp copy of
  `samples/welcome.txt` and asserts the window title (`<file> - smoo`) via
  System Events.
