# Fleam IDE tests

End-to-end tests that drive the real `apps/fleam-ide/bin/fleam-ide` binary
through its JSON-lines headless protocol, its built-in language server, a
live `lldb-dap` session, and the real SDL3 window.

## Run

```sh
cd tests/fleam-ide
python3 -m pytest -q
```

or, from the repo root:

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
scripts/test-all.sh fleam-ide      # builds the app, then runs the suite
```

`fleam_harness.py` adds `~/.capy/work/cplus-sdk-0.4.0/bin` to `PATH` for every
child process, so the tests find `c+` even when your shell does not.

Build first if you have not: `apps/fleam-ide/build.sh`.

## Files

| File | Tests | Needs |
| --- | --- | --- |
| `fleam_harness.py` | shared helpers: `binary()`, `Session` over `--headless`, `env_with_tools()`, the demo project path | — |
| `test_fleam_core.py` | 28 tests: open/save/edit/undo/redo, selection, indent, find and replace, folder search, project index, completion, hover, go-to-definition, tree, config and i18n, keymap, diagnostics parsing, `--exec`, `--selftest` | binary |
| `test_fleam_lsp.py` | built-in LSP server (`--lsp`) over Content-Length stdio: `initialize`, `didOpen` diagnostics, completion, hover, definition; plus the editor as an LSP client against that server | binary + `c+ check` |
| `test_fleam_debug.py` | a real debug session through `lldb-dap`: launch the debug build, stop at `F9` breakpoint, read the stopped frame and locals, step, continue | binary + `lldb-dap` (macOS Command Line Tools) |
| `test_fleam_ui.py` | opens the SDL3 window, runs the `--ui-demo` tour and checks all 9 rendered frames (BMP header, size, differing content), then checks a normal GUI launch stays alive | binary + a display (skips on headless Linux) |

## Notes

- Everything is local; no network is used. Temp project folders are made per
  test and removed afterwards.
- `test_fleam_ui.py` skips automatically when `DISPLAY` and `WAYLAND_DISPLAY`
  are both unset on Linux; on macOS it always runs (the window opens
  momentarily during the test).
- Timeouts: the LSP tests allow up to 60 s for a `didOpen` diagnostic round
  trip because the first `c+ check` compiles the C+ runtime headers.
