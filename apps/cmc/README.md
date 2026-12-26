# cmc — Midnight Commander-style dual-pane file manager in Modern C+

`cmc` is a full-screen, keyboard-driven file manager written in Modern C+: two directory
panels side by side, an F-key bar, pull-down menus, a text/hex viewer, an editor, archive
browsing (`.zip`, `.tar`, `.tar.gz`, `.tgz`) and copy / move / mkdir / delete operations with
overwrite confirmation. Everything is rendered by its own cell-grid screen engine that emits
only the rows that changed.

![cmc dual-pane panels](../../docs/screenshots/cmc/panels.png)

## Features

**Panels** — long and brief listings, sort by name / extension / size / modify time in either
direction, hidden-file toggle, glob filter, marks (Space / Ins), select / unselect / invert by
mask, panel swap, rescan, two independent current directories, per-panel item count, free-space
style status line for the entry under the cursor.

**File operations** — F5 copy (files, directory trees, marked sets) with a Yes / No / All
overwrite prompt, F6 move (rename inside a filesystem, copy + delete across), F7 mkdir with
nested paths, F8 delete of files and whole trees behind a Yes / No confirmation. Every failure
path reports the errno text instead of dying: permission denied, destination missing, copying a
file onto itself, copying a directory into its own subtree.

**Viewer (F3)** — text view with line/percentage status, `/` search with `n` to repeat, `h` hex
dump, PgUp/PgDn/Home/End scrolling.

**Editor (F4)** — full-screen text editor with insert/overwrite, Backspace/Delete, Enter,
line cut (Ctrl-K), find (Ctrl-F), goto line (Ctrl-G), save (F2 / Ctrl-S), and a
Save / Discard / Cancel prompt on quit when the buffer is modified.

**Archives** — `.zip`, `.tar`, `.tar.gz` / `.tgz` open *inside a panel* like a directory: Enter
browses, F3 views an entry, F5 extracts to the other panel, Left leaves the archive. The
DEFLATE inflate, gzip wrapper, zip central-directory reader and tar (ustar / pax / GNU long
name) reader are written in C+ — no zlib, no libarchive.

**Menus and dialogs** — Left / File / Command / Options / Right pull-down menus with separators
and check marks, a hotlist of directories (Ctrl-\\, add / delete / jump), an F1 help overlay and
a command line that understands `cd`, `mkdir`, `quit` and shell commands.

**Terminal handling** — raw mode with restore on exit and on SIGINT, Alt-screen, resize
(SIGWINCH) handling, ESC timing so a lone Esc does not wait for a sequence, UTF-8 aware cell
widths, box-drawing borders, 8/16 colour SGR output.

## Why C+

The whole file manager — screen grid, key decoder, listing, archive readers, viewer, editor —
is 7,552 lines of Modern C+ in 9 files, and the release binary is 254 KB with no third-party
dependency at all. The cell-grid renderer plus the row-span diff writer keeps a keystroke at a
few hundred bytes of output, and the archive support needed no libz: the DEFLATE decoder is
about 300 lines of C+.

| Source | Lines | Role |
| --- | ---: | --- |
| `src/app.hp` | 2,501 | state machine, rendering, menus, dialogs, operations, script runner |
| `src/main.cp` | 1,342 | CLI, interactive loop, `--snapshot` / `--script` / `--bench` / `--selftest` |
| `src/archive.hp` | 985 | inflate, gunzip, zip, tar / tar.gz readers, extract |
| `src/screen.hp` | 627 | cell grid, ANSI diff present, UTF-8 widths, terminal guard |
| `src/fs.hp` | 535 | entries, panes, sort/filter/marks, copy / move / delete / mkdir |
| `src/cmc.hp` | 469 | growable buffer, string, path and text helpers |
| `src/editor.hp` | 465 | editor buffer, rendering, find, goto |
| `src/viewer.hp` | 374 | text / hex viewer and search |
| `src/keys.hp` | 254 | escape-sequence decoder and script token table |

## Build and run

```sh
bash apps/cmc/build.sh --release        # macOS / Linux -> bin/cmc, dist/cmc-macos-arm64
apps/cmc/bin/cmc                        # start with . on the left and $HOME on the right
apps/cmc/bin/cmc --left ~/src --right /tmp
```

The compiler is the C+ toolchain (`c+` 0.3.3-alpha). `build.sh` calls it with
`--release --default --no-werror --sanitize=none -I src` so the files find each other through
`#include "app.hp"`. `run.sh` builds when needed and runs the binary.

**Windows:** `build.ps1` is shipped and documents the intended `c+ -o bin/cmc.exe` invocation,
but the terminal layer uses POSIX `termios` / `ioctl`, so the interactive TUI is **not supported
on Windows** today. `--help`, `--version`, `--selftest`, `--snapshot`, `--script` and `--bench`
are terminal-independent and are the parts that would work if the toolchain builds it.

## Usage

```sh
cmc                          # left = ., right = $HOME
cmc /etc /var                # two explicit directories
cmc --left ~/src --right ~   # same, as flags
cmc --help                   # option summary and key list
cmc --version
cmc --selftest               # 14 built-in checks, exit 0 when all pass
cmc --snapshot --width 108 --height 30 --ansi   # one frame with ANSI colours (no tty needed)
cmc --script "home down down down down f3"      # drive the real key handler and print the frame
cmc --bench render --frames 1000                # micro benchmark: render | list | copy
```

### Keys

| Key | Action | Key | Action |
| --- | --- | --- | --- |
| F1 | help overlay | F2 / F9 | pull-down menu |
| F3 | view file | F4 | edit file |
| F5 | copy file / extract archive entry | F6 | move / rename |
| F7 | create directory | F8 | delete (asks first) |
| F10 | quit | Tab | switch panel |
| Enter | enter directory / open archive / view file | Left, Backspace | parent directory |
| Up / Down / Home / End / PgUp / PgDn | move the cursor | Space, Ins | mark the entry |
| Ctrl-S | search by name | Ctrl-F | glob filter |
| Ctrl-R | rescan both panels | Ctrl-U | swap panels |
| Alt-H | hidden files | Ctrl-\\ | directory hotlist |

Inside the viewer: `/` search, `n` next match, `h` hex view, `q` quit.
Inside the editor: Ctrl-F find, Ctrl-G goto line, Ctrl-K cut line, F2 / Ctrl-S save, Ctrl-Q quit.

The command line at the bottom accepts `cd <dir>`, `mkdir <dir>`, `quit`, and any shell
command (shell commands need a real terminal; they are refused in `--script` mode).

### Scripted frames

`--script` feeds tokens through the same key handler the interactive loop uses and prints the
resulting frame, which makes behaviour testable without a terminal:

```sh
cmc --script "f7 type:newdir enter"                    # mkdir through the real dialog
cmc --script "home down f8 enter"                      # delete the first entry, confirm Yes
cmc --script 'f9 down down down enter'                 # Options -> Sort by Size
cmc --script "end enter"                               # open the last entry as an archive
```

Tokens: `up down left right home end pgup pgdn enter tab btab bs del ins esc space f1..f12`,
`c-s c-f c-r c-u c-q c-a c-e c-k c-g c-l c-backslash`, `m-h m-! m-* m-s`, `type:TEXT`,
`keys:ABC`, `snapshot`, `wait`, and quoted strings inside `type:"..."`.

## Midnight Commander compatibility

| Area | Midnight Commander | cmc | Status |
| --- | --- | --- | --- |
| Dual panels, long listing, Tab switching | yes | yes | parity |
| Sort by name / extension / size / time, reverse | yes | yes | parity |
| Hidden files toggle, glob filter | yes | yes | parity |
| Marks, select / unselect / invert by mask | yes | yes | parity |
| F3 viewer (text, hex, search) | yes | yes | parity |
| F4 editor (find, goto, line cut, save prompt) | yes | yes | parity |
| F5 copy, F6 move, F7 mkdir, F8 delete | yes | yes | parity |
| Overwrite Yes / No / All prompt | yes | yes | parity |
| Pull-down menus (Left / File / Command / Options / Right) | yes | yes | parity |
| F1 help overlay, F10 quit | yes | yes | parity |
| Directory hotlist | yes | yes | parity |
| Command line with `cd` / `mkdir` / shell | yes | yes | parity |
| Brief listing mode | yes | yes | parity |
| `.zip` / `.tar` / `.tar.gz` opened in a panel | yes (external) | yes | parity |
| Resize, SIGINT terminal restore, UTF-8 widths | yes | yes | parity |
| Zip64 archives, encrypted zip entries | yes | error message | **gap** |
| `.gz`, `.bz2`, `.xz`, `.7z`, `.rar` single-file / other formats | yes | not opened | **gap** |
| FTP / SFTP / SMB panels, shell links | yes | no | **gap** |
| Subshell integration, user menu, extension commands | yes | no | **gap** |
| Mouse, themes / skins, i18n | yes | no | **gap** |
| Internal `mcedit` syntax highlighting | yes | plain text | **gap** |
| Windows terminal | yes (console) | unsupported (POSIX termios) | **gap** |

## Tests

```sh
python3 -m unittest tests/cmc/test_cmc.py     # 84 tests, ~20 s
apps/cmc/bin/cmc --selftest                   # 14 built-in checks
bash scripts/test-all.sh cmc                  # repo-level wrapper
```

`tests/cmc/test_cmc.py` builds nothing (it uses the binary that `build.sh` produced) and
covers the CLI contract, frame layout, every operation, archives, negatives, and 6 real pty
sessions driven through a small ANSI terminal emulator. See
[`tests/cmc/README.md`](../../tests/cmc/README.md).

## Benchmark

Measured on this Apple Silicon MacBook Pro (arm64) with the release binary
(`python3 benchmarks/cmc/bench.py`). Full tables and method:
[`benchmarks/cmc/results.md`](../../benchmarks/cmc/results.md).

**Frame render + diff write** (240-entry directory, cursor moves every frame, 1,000 frames):

| Terminal | Diff fps | Full redraw fps | Bytes/frame (diff) | Bytes/frame (full) |
| --- | ---: | ---: | ---: | ---: |
| 80x24 | 58,903 | 41,271 | 197.8 | 3,821.2 |
| 120x40 | 25,046 | 11,251 | 376.9 | 9,316.4 |
| 200x60 | 8,512 | 2,733 | 573.1 | 19,063.2 |

The diff writer emits 3–5% of the bytes of a full redraw and stays faster than one at every size.

| Metric | cmc | Reference | Note |
| --- | ---: | ---: | --- |
| Listing 5,000 files (load + sort) | 33.8 ms | 68.8 ms (`ls -la`) | 147,998 entries/s |
| Copy 32 MiB | 186.1 MiB/s | 163.0 MiB/s (`cp`) | both disk-cache bound; the order flips between runs |
| Startup to first frame (`--snapshot` 120x40) | 7.45 ms | 41.46 ms (`ls -la`) | process spawn included |
| Release binary | 254,000 bytes | — | no dependencies |

Both 32 MiB copy figures move by ±30% between runs on this laptop (the file sits in the disk
cache), so the copy row is not a stable ranking; earlier runs measured `cp` ahead at 219.9 vs
145.0 MiB/s. The render, listing and startup rows repeat within a few percent.

## Screenshots

| | |
| --- | --- |
| ![panels](../../docs/screenshots/cmc/panels.png) Dual-pane listing | ![menu](../../docs/screenshots/cmc/menu.png) Left pull-down menu |
| ![viewer](../../docs/screenshots/cmc/viewer.png) Text viewer (F3) | ![editor](../../docs/screenshots/cmc/editor.png) Editor (F4), modified buffer |
| ![archive](../../docs/screenshots/cmc/archive.png) `.zip` opened in a panel | ![confirm](../../docs/screenshots/cmc/confirm.png) Delete confirmation (F8) |
| ![hotlist](../../docs/screenshots/cmc/hotlist.png) Directory hotlist (Ctrl-\\) | |

All frames are produced by `python3 benchmarks/cmc/make_screenshots.py`, which renders real
`--snapshot` / `--script` output through an ANSI → HTML converter and captures it with headless
Chrome.
