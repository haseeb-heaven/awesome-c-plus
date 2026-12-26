# cedit tests

```sh
python3 -m pytest tests/cedit -q
# or the shell suite directly:
bash tests/cedit/run_tests.sh
```

Zero network. The shell suite needs the C+ compiler (`$CPLUS`,
`~/.capy/work/cplus-sdk/bin/c+` or `c+` on PATH) and, for the GUI half, SDL3
development files (`pkg-config sdl3`); without SDL3 the core tests still run
and the GUI section reports `SKIP`.

What runs:

* **Core unit tests** — `test_core.cp` compiled against
  `apps/cedit/src/*.hp` (no SDL): buffer, UTF-8 caret movement, undo/redo,
  find & replace with match case, Markdown parser, HTML export, syntax
  highlighter and untrusted-input handling; 83 assertions, expects
  `CEDIT_CORE_TESTS passed=83 failed=0`.
* **App build** — `apps/cedit/build.sh --debug` builds `apps/cedit/bin/cedit`
  (needs `pkg-config sdl3`).
* **Proof run** — `SDL_VIDEODRIVER=dummy cedit --proof ...` loads
  `fixtures/demo.md`, types a heading, replaces `alpha` → `omega` with match
  case, toggles split/theme, runs a slash command, undoes/redoes, exports HTML
  and captures three BMP screenshots. Expects `CEDIT_PROOF ok=1` with
  `replaced=2 case_sensitive=1 ... html_checks=14 shots=3`.
* **HTML export checks** — doctype, headings, inline styles, code fences with
  language classes, task list, alert, table alignment, horizontal rule,
  match-case replace result.
* **Screenshots** — the three BMPs are BMPs and larger than 100 KB.
* **Untrusted text export** — `<script>` and invalid UTF-8 are escaped in the
  output.
* **Negative control** — the proof fails (`CEDIT_PROOF ok=0`) on an empty
  fixture, so the checks are not a rubber stamp.
