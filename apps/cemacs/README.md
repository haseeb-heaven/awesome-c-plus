# cemacs — an extensible terminal editor in C+

`cemacs` is a real, working Emacs-style terminal editor written in Modern C+.
It has buffers, windows (splits), a minibuffer with completion, keymaps,
major and minor modes with syntax highlighting, incremental search,
`M-x` command execution over 93 registered commands, an undo/redo ring, a
dired-style file manager, and an **extensible init file** written in a small
Lisp-like language (the C+ mini-language) that can set variables, bind keys
and define new commands.

```
 1  /* demo.cp - a small C+ program shown in the cemacs screenshot. */
 2  #include <stdio.h>
 3  #include <string.h>
 4
 5  class Counter {
 6      int value;
 ...
-  demo.cp                     L21:C12  54%  (C+ LN)
I-search: fib
```

![cemacs editing a C+ file in split windows](../../docs/screenshots/cemacs/cemacs-editing.png)

![cemacs dired directory listing](../../docs/screenshots/cemacs/cemacs-dired.png)

![cemacs incremental search](../../docs/screenshots/cemacs/cemacs-isearch.png)

## Why C+?

C+ is C17 with deterministic ownership (`resource struct`, `class`, RAII
destructors) and a safe compiler that rejects nullable-pointer misuse and
unchecked I/O. cemacs is a single translation unit of ~7 100 lines of C+ that
compiles to a 236 KiB standalone binary with no runtime dependencies — fast
start-up, no interpreter, no GC, and no scripting dependency other than the
editor's own C+ mini-language evaluator.

## Build and run

```bash
# macOS / Linux (C+ 0.4.0-alpha in PATH or $CPLUS)
bash apps/cemacs/build.sh            # release build -> bin/cemacs, dist/cemacs-<os>-<arch>
./apps/cemacs/dist/cemacs-macos-arm64 README.md

# or through the repository runner
scripts/build-all.sh cemacs
```

- `build.sh` honors `$CPLUS` (default `c+`), accepts `--release` (default) or
  `--debug`, and copies the release binary to
  `dist/cemacs-<os>-<arch>` (`macos-arm64`, `linux-x86_64`, `linux-arm64`).
- **Windows:** `build.ps1` reports that Windows is not supported yet and exits
  non-zero. The terminal layer (`termios` raw mode, `ioctl(TIOCGWINSZ)`,
  `SIGWINCH`, `select`, `popen`) is POSIX-only; a Win32 console backend is
  needed before a Windows build can be honest.
- Toolchain: C+ v0.4.0-alpha (`scripts/bootstrap-toolchain.sh` installs it).

## Usage

```
cemacs [OPTIONS] [FILE...]          interactive editor (needs a terminal)
cemacs --script FILE [FILE...]      scripted session, prints a report
cemacs --keys "C-x C-f a.txt RET"   run a key sequence non-interactively
cemacs --eval "(+ 1 2)"             evaluate a mini-language expression
cemacs --selftest                   built-in self-test (30 checks)
cemacs --list-commands              every registered command (name + docstring)
cemacs --describe-command NAME      documentation + key bindings for NAME
cemacs --dump-buffer / --dump-screen   print the buffer / rendered screen
```

Other options: `--help`, `--version`, `--init FILE`, `--no-init`,
`--mode NAME`, `--size WxH` (viewport for `--dump-screen`, default 100×30).
Run `cemacs --help` for the complete reference.

### Key bindings (cheat sheet)

| Keys | Command | Keys | Command |
| --- | --- | --- | --- |
| `C-f` / `C-b` | forward / backward char | `C-x C-f` | find file |
| `C-n` / `C-p` | next / previous line | `C-x C-s` | save buffer |
| `C-a` / `C-e` | beginning / end of line | `C-x C-w` | write file (save as) |
| `M-f` / `M-b` | forward / backward word | `C-x b` | switch buffer |
| `M-<` / `M->` | buffer start / end | `C-x C-b` | list buffers |
| `M-g g` | goto line | `C-x k` | kill buffer |
| `C-v` / `M-v` | scroll up / down | `C-x d` | dired |
| `RET` / `C-j` | newline / newline + indent | `C-x C-c` | quit |
| `TAB` | indent | `C-x 2` / `C-x 3` | split below / right |
| `C-d` / `BS` | delete char / backspace | `C-x o` | other window |
| `C-k` / `M-d` | kill line / kill word | `C-x 0` / `C-x 1` | delete window / others |
| `C-w` / `M-w` / `C-y` | kill / copy region, yank | `C-x +` | balance windows |
| `C-SPC` / `C-x C-x` | set mark / exchange | `C-s` / `C-r` | incremental search |
| `C-x h` | mark whole buffer | `M-%` | query replace |
| `C-/`, `C-_`, `C-x u` | undo (`M-_` redo) | `M-x` | run command by name |
| `M-u` / `M-l` / `M-c` | upper / lower / capitalize word | `C-h ?` | keybinding cheat sheet |
| `M-;` / `M-q` | comment line / fill paragraph | `C-h k` / `C-h f` / `C-h v` | describe key / command / variable |
| `M-^` | join line | `M-:` | eval mini-language expression |
| `C-o` / `C-t` | open line / transpose chars | `M-!` | shell command |
| `C-g` | cancel / quit | | |

**dired mode keys:** `n`/`p` next/prev, `RET` open entry, `^` up directory,
`g` refresh, `m` toggle mark, `d` mark for deletion, `u` unmark all, `x`
delete marked (asks `yes`/`no`), `R` rename, `+` create directory.

## Architecture

Single translation unit (`src/cemacs.cp`) composed of seven headers:

| File | Lines | Responsibility |
| --- | --- | --- |
| `src/ce_base.hp` | ~260 | allocation, growable strings, file and path helpers |
| `src/ce_editor.hp` | ~960 | buffers, undo groups, kill ring, windows/split tree, keymaps, dired, editor state |
| `src/ce_lex.hp` | ~330 | per-mode syntax classification (C+, Python, JSON, Markdown) |
| `src/ce_lisp.hp` | ~1 100 | the C+ mini-language: arena, parser, evaluator, ~75 builtins, hooks |
| `src/ce_ui.hp` | ~480 | cell-grid screen, UTF-8 widths, ANSI output, window/modeline rendering |
| `src/ce_cmd.hp` | ~1 900 | command registry, keymaps, minibuffer state machine, 93 commands |
| `src/ce_loop.hp` | ~1 000 | raw terminal input, escape decoding, script driver, selftest |

Design notes:

- **Buffers** are flat byte arrays with per-command undo groups; every
  insertion/deletion is recorded as an inverse op, so undo/redo restore both
  text and point/mark. Point is tracked per window; marks are buffer-window
  local like in Emacs.
- **Windows** form a binary split tree (`WinNode`) laid out at draw time into
  a double-buffered cell grid; inactive windows show a dim mode line.
- **Keys** are decoded from bytes/chords (`C-x`, `M-x`, `RET`, arrows, F-keys)
  into canonical tokens, resolved against the buffer's major-mode keymap and
  then the global keymap, with prefix-key pending state (`C-x-` in the echo
  area).
- **Commands** share one registry; init-script commands are recorded as
  mini-language lambdas and dispatched through the same `M-x` path.
- **The mini-language** is a Lisp-1 with lexical closures (`let`, `lambda`,
  `defun`, `funcall`, `apply`, `map`, `mapc`), numbers, strings, lists,
  `setq`/`defvar`/`set`, `if`/`cond`/`when`/`unless`/`and`/`or`/`not`/`while`,
  and editor builtins (`insert`, `goto-char`, `point`, `buffer-string`,
  `buffer-name`, `line-start`, `line-end`, `current-date`, `search-forward`,
  `replace-all`, `delete-region`, `save-buffer`, `open-file`,
  `set-buffer-mode`, `current-line`, `line-count`, `buffer-modified-p`,
  `buffer-names`, `getenv`, `message`, `print`, `format`,
  `define-key`, `global-set-key`, `local-set-key`, `add-hook`, `run-hook`,
  `command`, `load-file`, `eval`, `error`, `exit`, `upcase`, `downcase`,
  `char`/list/string functions, arithmetic and comparisons). Iteration is
  bounded at 1 000 000 steps per `while` loop.

## Init file (`~/.cemacsrc`)

The init file is loaded at start-up (skip with `--no-init`, override with
`--init FILE` or the `CEMACS_INIT` environment variable) and is evaluated by
the C+ mini-language. `examples/init.cemacsrc` is a complete worked example:

```lisp
; settings
(setq tab-width 4)
(setq indent-width 4)
(setq auto-fill-column 72)
(setq line-numbers t)
(setq syntax-highlight t)
(setq backup-files nil)

; key bindings
(global-set-key "C-c c" "comment-dwim")
(global-set-key "C-c d" "dired")
(local-set-key "C-c t" "insert-timestamp")

; a user-defined command, callable with M-x or a key
(command "insert-timestamp"
         "Insert an ISO date stamp at point."
         (lambda () (insert "-- " (current-date) " --")))

(command "shout-line"
         "Uppercase the letters on the current line."
         (lambda ()
           (let ((start (line-start)) (end (line-end)))
             (let ((text (upcase (substring (buffer-string) start end))))
               (goto-char start) (delete-region start end) (insert text)))))

; hooks: before-save, after-save, on-open
(add-hook "before-save" (lambda () (message "saving %s" (buffer-name))))
```

Settable editor variables: `tab-width`, `indent-width`, `fill-column` /
`auto-fill-column`, `line-numbers`, `column-numbers`, `syntax-highlight`
(alias `highlight`), `auto-fill`, `backup-files`, `whitespace-mode`,
`overwrite-mode`. Init errors are reported on the echo area and on stderr;
an explicitly requested `--init FILE` that fails exits non-zero, while a
broken default `~/.cemacsrc` is reported and ignored so the editor still
starts.

## Scripted sessions

The `--script FILE` driver runs deterministic sessions through the **same**
key engine and commands as the interactive UI (it is what the golden tests
use). One directive per line, `#` starts a comment:

| Directive | Meaning |
| --- | --- |
| `type TEXT` | type literal text |
| `keys TOKENS` | feed keys: `C-x`, `M-x`, `C-s`, `RET`, `SPC`, `TAB`, `ESC`, `BS`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `HOME`, `END`, `PGUP`, `PGDN`, `F1`–`F12`; other tokens are typed literally |
| `eval EXPR` | evaluate a mini-language expression, print `eval => VALUE` |
| `resize WxH` | change the viewport size |
| `assert-buffer: TEXT` | whole current buffer equals TEXT (`\n`, `\t`, `\s`, `\e`, `\\` escapes) |
| `assert-contains: TEXT`, `assert-not-contains: TEXT` | substring checks |
| `assert-echo: TEXT` | the echo area contains TEXT |
| `assert-point: N`, `assert-line: N`, `assert-col: N` | point position |
| `assert-mode: NAME`, `assert-buffer-name: NAME`, `assert-modified: yes\|no`, `assert-windows: N` | buffer/window state |
| `assert-screen-contains: TEXT`, `assert-screen-not-contains: TEXT` | rendered screen text |
| `assert-file-contains: PATH TEXT`, `assert-file-exists: PATH`, `assert-file-missing: PATH` | on-disk file state |
| `dump-buffer`, `dump-echo`, `dump-screen` | print the current state |

The session prints `SCRIPT OK: <file> (lines, assertions, keys)` and exits 0
when every line and assertion passed; a failing assertion prints
`FAIL <file>:<line>: <reason>` on stderr and exits 1.

## Feature and compatibility matrix (vs GNU Emacs)

| Area | cemacs | GNU Emacs | Notes / gaps |
| --- | --- | --- | --- |
| Buffers, visiting, save/save-as, revert, insert-file | ✅ | ✅ | no auto-save, no lockfiles (`.#file`) |
| Multiple windows, split below/right, other-window, delete-others | ✅ | ✅ | no resizing by mouse, no `enlarge-window` |
| Minibuffer with editing keys, history, TAB completion | ✅ | ✅ | completion is longest-prefix + candidate list, no fuzzy matching |
| Keymaps (global + major mode + prefix keys + user bindings) | ✅ | ✅ | no minor-mode keymaps, no keyboard macros |
| Major modes | ✅ C+, Python, JSON, Markdown, Text, Dired, Fundamental, Help | ✅ | regex-based decoration and indentation engines are simpler; no treesitter |
| Minor modes | ✅ line numbers, column numbers, auto-fill, overwrite, whitespace, read-only, syntax highlight | ✅ | they are editor-wide flags, not true per-buffer minor-mode instances |
| Syntax highlighting | ✅ per-mode lexer, 16-colour ANSI | ✅ | block comments carry across lines only when the block starts within the first 200 KB of the buffer |
| Incremental search `C-s`/`C-r` | ✅ live match highlight, wrap | ✅ | plain substring only — **no regex search**, no search rings |
| Query replace | ✅ `y`/`n`/`!`/`q` | ✅ | no regex, no `C-r`/`C-w` answers |
| `M-x` command registry + completion | ✅ 93 commands | ✅ | — |
| Help: describe-command/key/variable, cheat sheet, list-commands | ✅ | ✅ | `C-h` buffer is read-only plain text |
| Undo / redo | ✅ per-command groups | ✅ | no undo-tree/undo-amalgamate |
| Kill ring + yank | ✅ | ✅ | no `yank-pop` (`M-y`) |
| Dired | ✅ listing, mark, delete with confirmation, rename, mkdir, open, up, refresh | ✅ | no mark-based copy (`C`), no wildcards, no subdirectory insertion |
| Init file scripting | ✅ C+ mini-language (Lisp-like) | ✅ Emacs Lisp | **not Elisp**: no macros, no dynamic scoping, no `defvar` specials, bounded loops, no `require`/`load-path`, ~75 builtins |
| Hooks | ✅ before-save, after-save, on-open | ✅ | no per-mode hooks |
| UTF-8 | ✅ display width aware, codepoint movement | ✅ | no combining-mark width handling, no bidi |
| Mouse, GUI, images, Org, packages, daemon | ❌ | ✅ | terminal only, no package system, no embedding |
| Shell command `M-!` | ✅ output in `*shell*` buffer | ✅ | synchronous `popen`, no PTY, no interactive shell buffer |
| Multiple files on the command line | ✅ first file shown, others opened as buffers | ✅ | no split per file |

Honest gaps are deliberate scope decisions for a self-contained editor: there
is no regex engine, no Elisp compatibility, and no Windows terminal backend.

## Command set (93 commands)

Movement (`forward-char`, `next-line`, `forward-word`, `goto-line`,
`scroll-up`, `forward-paragraph`, …), editing (`kill-line`, `kill-word`,
`kill-region`, `yank`, `transpose-chars`, `upcase-word`, `indent-line`,
`comment-dwim`, `fill-paragraph`, …), undo/redo, marks, buffers, windows,
search (`isearch-forward`, `isearch-backward`, `query-replace`,
`replace-string`), dired (12 commands), modes (6 major + 7 minor toggles),
help (5), scripting (`eval-expression`, `load-file`) and utilities
(`shell-command`, `about-cemacs`, `keyboard-quit`). `--list-commands` prints
all of them with their docstrings.

## Tests

```bash
python3 -m unittest tests/cemacs/test_cemacs.py -v   # or: python3 -m pytest tests/cemacs -q
bash scripts/test-all.sh cemacs
```

90 end-to-end tests: CLI surface, in-process `--selftest` (30 checks covering
buffer/undo/lexer/mini-language/keymaps/search/dired/windows/script driver),
scripted editing sessions, dired flows, window splits, golden sessions
(`tests/cemacs/golden/*.script` + `.expected`), negative tests, and
pseudo-terminal tests that drive the real interactive TUI (typing, saving,
quitting, search, `SIGWINCH` resize, modified-buffer guard, `C-g`).

## Benchmark

Measured on Apple M2 / macOS 27.2.0 with the release binary
(see [`benchmarks/cemacs/results.md`](../../benchmarks/cemacs/results.md)):

| Metric | cemacs (C+) | Python reference |
| --- | --- | --- |
| startup (`--version`) | 0.57 ms | 43.45 ms (`python3 -c pass`) |
| open + edit + save (200 KB) | 16.49 ms | 3.62 ms |
| insert 100 000 characters | 251.86 ms (0.38 MB/s) | — |
| incremental search (1 MB, 12-char query) | 48.26 ms/query | 0.021 ms/query (`str.find`) |
| undo 2 000 edits | 10.36 ms (193 135 undo/s) | — |
| TUI frame render (120×40) | 1.65 ms/frame (~607 fps) | — |
| release binary size | 241 848 bytes | — |

## Layout

```
apps/cemacs/
  src/                 ce_base.hp, ce_editor.hp, ce_lex.hp, ce_lisp.hp,
                       ce_ui.hp, ce_cmd.hp, ce_loop.hp, cemacs.cp
  examples/init.cemacsrc   documented example init file
  build.sh, build.ps1, run.sh, README.md
  dist/cemacs-macos-arm64  release binary
tests/cemacs/            test_cemacs.py, golden/, README.md
benchmarks/cemacs/       bench.py, results.md
docs/screenshots/cemacs/ cemacs-editing.png, cemacs-dired.png, cemacs-isearch.png
```
