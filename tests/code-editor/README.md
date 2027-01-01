# code-editor tests

End-to-end tests for `apps/code-editor` (the GTK4 + GtkSourceView code editor
whose shared Modern C+ core also builds to WebAssembly).

```sh
python3 -m pytest tests/code-editor/test_code_editor.py -q
# or
python3 tests/code-editor/test_code_editor.py
```

The module builds the binary first (`apps/code-editor/build.sh`, needs
`c+ 0.4.0-alpha`, `clang`, `pkg-config`, GTK 4.10+ and GtkSourceView 5). Set
`CODE_EDITOR_SKIP_BUILD=1` to reuse an existing `apps/code-editor/bin/code-editor`.

What the suite covers:

- `--selftest`: the headless core (`TextBuffer`, `UndoHistory`, `TextSearch`,
  `LanguageMap`, `SyntaxHighlighter`) — 59 checks: line index, insert/erase,
  undo/redo, single-step replace-all undo, case-sensitive and whole-word
  search, wrap-around, language detection per extension and per-language
  token classification (C+ comments/strings/numbers/preprocessor, Python
  triple quotes, JSON keys, Markdown fences, JS template strings, shell
  keywords).
- `--smoke`: drives the real GTK4 window — window/menubar/toolbar/tabs/editor/
  find bar/status bar/dialogs present, the C+ language spec loaded, a sample
  opened, find counts and selects, find-next steps, replace one, undo, redo,
  replace-all with single-step undo, go-to-line, a second tab with typing and
  undo, dark and light themes, two PNG screenshots and a save-as round trip.
  Langauge detection is re-checked for every shipped sample (`.cp`, `.py`,
  `.js`, `.json`, `.md`, `.sh`). Skipped automatically when no display server
  is reachable.
- Source style: the core is Modern C+ classes, GTK headers stay in the C shim,
  the wasm build is registered in `web/build-wasm.sh` and `web/index.html` and
  the release binary is committed under `dist/`.

WebAssembly coverage lives in `tests/wasm`:

```sh
node tests/wasm/smoke.mjs                 # instantiates code-editor.wasm and drives the core
node tests/wasm/code_editor_browser.mjs . # headless Chrome: typing, find, replace, tabs, theme
python3 -m unittest tests/wasm/test_wasm.py -v
```
