# cemacs tests

End-to-end tests for `apps/cemacs` (an Emacs-style terminal editor written in C+).

## Running

From the repository root:

```bash
# build the binary once (tests build it automatically if it is missing)
bash apps/cemacs/build.sh

# pytest
python3 -m pytest tests/cemacs -q

# or unittest
python3 -m unittest tests/cemacs/test_cemacs.py -v

# through the root runner
bash scripts/test-all.sh cemacs
```

The suite needs only Python 3 (standard library). It never touches the network
and creates all temporary files inside `tempfile.mkdtemp()` directories.

## Layout

| File | Covers |
| --- | --- |
| `test_cemacs.py` | CLI surface, editing sessions, dired, windows, negative paths, golden sessions and the pty-driven interactive TUI |
| `golden/*.script` | Scripted editor sessions (command sequences) captured as golden tests |
| `golden/*.expected` | Expected stdout of the matching script (run with `--size 64x14`) |
| `README.md` | This file |

## What the tests exercise

- **Unit-level (through the CLI):** `--version`, `--help`, `--selftest` (30
  in-process checks of the buffer, undo, lexer, mini-language, key parsing,
  keymaps, search, dired, window tree and script driver), `--eval`,
  `--list-commands`, `--describe-command`.
- **Integration (scripted sessions):** editing, saving, multi-buffer flows,
  undo/redo, mark/kill/yank, incremental search, query-replace, auto-indent,
  comment-dwim, fill-paragraph, overwrite mode, case commands, UTF-8 editing,
  revert, insert-file, help commands, the C+ mini-language init file, dired
  (list, mark, delete with confirmation, rename, mkdir, up-directory) and
  window splits.
- **End-to-end (real pseudo-terminal):** starting the TUI on a file, typing,
  saving with `C-x C-s`, quitting with `C-x C-c`, incremental search,
  `SIGWINCH` resize, the modified-buffer quit guard and `C-g` cancelling a
  minibuffer prompt.
- **Golden sessions:** `editing`, `isearch`, `search_replace`, `modes`
  (rendered screen), `dired`, `windows`, `undo`, `init_language`.
- **Negative paths:** failing assertions, unknown directives, missing script,
  undefined command and key sequence, killing/ quitting with modified buffers,
  deleting the only window, kill-region without a mark, switching to a missing
  buffer, goto-line out of range, read-only buffers, non-directory dired,
  mini-language errors, unreadable files, dired delete without marks and a
  non-directory argument to `--size`.

## Golden sessions

Each `golden/<name>.script` is a deterministic session (directives such as
`keys`, `type`, `eval`, `assert-*`, `dump-buffer`, `dump-screen`). The test
runs it with `--size 64x14` in a temporary directory holding the fixtures
(`input.txt`, `sample.cp`, `hello.py`, `data.json`, `doc.md`, `adir/`) and
compares the whole stdout with `golden/<name>.expected`. To refresh an
expectation after an intentional behaviour change, re-run the script and
review the diff before committing.
