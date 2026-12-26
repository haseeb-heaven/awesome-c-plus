# smoo tests

```sh
python3 -m pytest tests/smoo/test_smoo.py -q
```

Zero network. `setUpModule` builds `apps/smoo/build.sh` (C+ + SDL3 + zlib +
CoreText/native-panel shim on macOS) unless the binary exists and
`SMOO_SKIP_BUILD=1`.

What runs (30 tests plus 1 screen-dependent GUI test):

* **`SmooSelftest`** — `smoo --selftest`; 146 checks inside the headless
  core: piece-table insert/delete/replace, multi-level grouped undo/redo,
  redo invalidation, line index maintenance, 150 KB add-buffer spill,
  find/replace (forward, backward, wrap, case, index/total, replace-all as
  one undo step), regex engine (classes, anchors, groups, alternation,
  case-insensitive, group replacement, invalid patterns), EOL detection /
  normalisation / CRLF write-back, line operations (duplicate, move,
  comment toggle for `//` and `#`, indent/outdent, delete, trim), incremental
  stats checked against a full scan after random edits, atomic save / backup
  / read-only and missing-directory errors, settings round-trip, syntax
  classification for all six languages with carry states, workspace tree and
  recent files. Also runs the release binary at `dist/smoo-macos-arm64`.
* **`SmooCli`** — `--version`, `--help`, `--tree` (nested), `--stats`,
  `--lang`, `--classify` (exact per-character style strings for C and
  Python, block-comment carry state), `--grep`, `--bench` JSON keys and
  bounds.
* **`SmooRegexCli`** — match positions/lengths/line numbers, `--icase`,
  group replacement (`$1`, `$2`), invalid-regex exit code, no-match exit code.
* **`SmooLineOpsCli`** — duplicate/move/delete, comment prefixes by file
  extension, block indent/outdent, trim trailing whitespace.
* **`SmooAtomicSave`** — atomic `--save` creates `<file>~` backups and leaves
  no temp files, CRLF round-trips, read-only targets and missing directories
  fail with a message and non-zero exit.
* **`SmooSettingsCli`** — defaults, `--set` persistence for
  theme/font/wrap/tab width/workspace/session, duplicate session dedupe,
  session clear, validation exit codes.
* **`SmooLargeFile`** — generates a 5 MB (~87k-line) document and asserts
  performance budgets for `--bench` (open, insert, delete, find, RSS),
  `--bench-ui` (per-frame visible-row work, caret moves, stats) and a real
  GUI screenshot of the 5 MB file within 10 s.
* **`SmooScreenshots`** — runs the real UI through `--screenshot` for the
  editor, find, replace, regex, palette, preferences, unsaved dialog, light
  and contrast scenes; asserts valid PNG dimensions, distinct scene renders
  and non-trivial file sizes.
* **`SmooGui`** (macOS) — launches the SDL3 window on a temp copy of
  `samples/welcome.txt` and asserts the window title (`<file> - smoo`) via
  System Events. This one needs an unlocked desktop; it skips with a clear
  reason when the screen is locked.

The screenshot suite runs through SDL's software renderer and needs no
unlocked display, so UI regressions are still caught on headless sessions.
