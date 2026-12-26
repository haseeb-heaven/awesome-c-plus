# cvi — a Vim-inspired modal editor in Modern C+

A real, usable modal text editor for the terminal, written in **Modern C+**
(default safe mode, `.cp`/`.hp` sources, C+ stdlib). cvi implements the Vim
editing model — normal / insert / visual / command modes, motions with counts,
operators with text objects, registers, marks, undo/redo, search and substitute,
ex commands, buffers and window splits — over an ANSI terminal UI with syntax
highlighting, line numbers and a status line.

![cvi editing a C+ source file with relative line numbers and syntax highlighting](../../docs/screenshots/cvi/main.png)

## Highlights

- **Modes**: Normal, Insert, Visual (char), Visual-Line, Command.
- **Motions** (count-aware): `h j k l`, arrows, `w W b B e E`, `0 ^ $ g_`,
  `gg G`, `:N`, `f F t T ; ,`, `%` bracket matching, `{ }` paragraphs,
  `+ - Enter Backspace Space`, `n N`, `* #`, marks `'a` / `` `a `` and `''`.
- **Operators**: `d c y > <` with any motion (`dw`, `d$`, `c2w`, `yG`, `d%`,
  `>j`), doubled for lines (`dd cc yy >> <<`), plus `x X D C s S Y r ~ J p P`.
- **Text objects**: `iw aw iW aW`, `i( a( i[ a[ i{ a{` (and `ib ab`),
  `i" a" i' a' i` a``, `ip ap` — usable with operators (`ciw`, `di(`, `dap`)
  and in Visual mode (`viwd`).
- **Registers**: unnamed `"`, named `a`–`z`, uppercase append `A`–`Z`,
  black hole `"_`.
- **Marks**: `m{a-z}`, `'{a-z}` (line), `` `{a-z} `` (position), and `''` /
  `` `` `` for the last jump.
- **Undo / redo**: `u`, `Ctrl-R`; one undo step per change command (an insert
  session is a single step); 400 levels / 64 MB of snapshots per buffer.
- **Search**: `/` and `?` forward/backward with wrap, `n` / `N`, `*` / `#`
  word under cursor, match highlighting, `:noh`.
- **Substitute**: `:[range]s/pattern/replacement/[g][i]`, `%`, line ranges
  (`:1,5s`), `'<,'>` from Visual mode, `&` = whole match, alternate
  delimiters (`:s#a#b#g`), repeat last with `:s`.
- **Ex commands**: `:w [file]`, `:wq`, `:x`, `:q`, `:q!`, `:qa!`, `:wa`,
  `:e [file]`, `:e!`, `:r file`, `:sp`, `:vsp`, `:only`, `:close`,
  `:ls`, `:b N`, `:bn`, `:bp`, `:bd`, `:N`, `:$`, `:d`, `:normal`, `:>>`,
  `:<<`, `:set`, `:noh`, `:undo`, `:redo`, `:reg`, `:marks`, `:version`.
- **Buffers & splits**: multiple buffers per session, horizontal (`:sp`) and
  vertical (`:vsp`) split panes with a real layout tree, `Ctrl-W w/h/j/k/l`
  navigation, `Ctrl-W s/v/c/o`.
- **Macros and repeat**: `q{a-z}` … `q` records, `@{a-z}` / `@@` plays, `.`
  repeats the last change (including insert sessions).
- **Syntax highlighting** (256-color): C / C++ / C+ (`.c .h .cp .hp .cpp ...`),
  Python, JavaScript/TypeScript, JSON, Markdown, shell scripts; multi-line
  block comments / triple-quoted strings / fenced code blocks carry state
  across lines.
- **UI**: line numbers (`:set number`), relative numbers (`:set relativenumber`),
  cursor line, bracket-safe gutter, per-window status line (mode badge,
  filename, `[+]`, line:col, percentage, `-- VISUAL --`), message line with
  Vim-style `E###` errors, search-match highlighting, visual selection,
  horizontal scrolling, cursor shape per mode (block in Normal, bar in Insert).
- **Headless / scriptable**: `--keys`, `--keys-file`, `--dump-buffer`,
  `--dump-screen`, `--dump-screen-plain`, `--dump-status`, `--write-to`,
  `--selftest` (115 internal checks), `--bench`.

More screenshots: [search highlight](../../docs/screenshots/cvi/search.png),
[visual line mode](../../docs/screenshots/cvi/visual.png),
[vertical split](../../docs/screenshots/cvi/split.png),
[insert mode](../../docs/screenshots/cvi/insert.png).

## Build

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"    # c+ 0.3.3-alpha
cd apps/cvi
./build.sh                 # release build -> bin/cvi and dist/cvi-macos-arm64
./build.sh --debug         # -O0 build with the default UBSan instrumentation
```

`build.sh` honours `$CPLUS`, accepts `--release` (default) or `--debug`, and
prints `bin/cvi` as its last line. The release build passes `--sanitize=none`
so the binary is self-contained; C+'s runtime safety checks (bounds, null,
ownership) stay on.

**Linux**: same `./build.sh` (the editor only needs a POSIX terminal and
libc). The script copies the binary to `dist/cvi-linux-x86_64` /
`dist/cvi-linux-arm64` on those hosts.

**Windows**: not supported yet — `build.ps1` explains why and exits non-zero:
C+ 0.3.3-alpha has no Windows compiler release (macOS arm64 + Linux only) and
the interactive layer uses POSIX `termios`. The headless modes are plain ANSI C
and will build once a Windows C+ toolchain exists; alternatively run under WSL.

## Run

```sh
./bin/cvi samples/tour.cp            # interactive editor
./bin/cvi --help                     # full command + key reference
./bin/cvi --version
./bin/cvi --selftest                 # 115 built-in checks
```

### Scripted / headless mode

```sh
# edit a file with keys, then dump the resulting buffer
./bin/cvi --keys 'gg/count\ndwA // n\e:wq\n' --dump-buffer file.cp

# render the screen (plain text or with ANSI colors) at a fixed size
./bin/cvi --size 100x30 --keys '/items\n' --dump-screen-plain samples/tour.cp
./bin/cvi --size 100x30 --dump-screen samples/tour.cp > screen.ansi

# status one-liner: mode, buffer, file, lines, modified, cursor, windows, message
./bin/cvi --keys 'jll' --dump-status samples/tour.cp
# mode=normal buf=1/1 file=samples/tour.cp lines=50 modified=0 cursor=2:3 windows=1 msg=
```

`--keys` syntax: `\e` or `\x1b` = Esc, `\n` or `\r` = Enter, `\t` = Tab,
`\b` = Backspace, `\xNN` = byte, `\\` = literal `\`; tokens `{Esc} {CR} {Tab}
{BS} {Del} {Up} {Down} {Left} {Right} {Home} {End} {PgUp} {PgDn}` and
`{C-r}`-style control keys.

### Key reference

| Area | Keys |
| --- | --- |
| Modes | `i a I A o O` insert · `v` visual · `V` visual-line · `:` ` / ` `?` command |
| Basic motions | `h j k l` ← ↑ ↓ → · `w W b B e E` · `0 ^ $` · `gg G` · `:N` `:$` |
| Find in line | `f{c} F{c} t{c} T{c}` · `;` `,` repeat |
| Structure | `%` matching bracket · `{ }` paragraph · `+ -` next/prev line |
| Search | `/pat` `?pat` · `n` `N` · `*` `#` · `:noh` |
| Edit | `x X r~ s S D C Y J u Ctrl-R . p P` · `>> <<` · `Ctrl-W` windows |
| Operators | `d c y > <` + motion / text object, or doubled (`dd cc yy`) |
| Text objects | `iw aw iW aW i( a( i[ a[ i{ a{ i" a" i' a' i` a` ip ap` |
| Registers | `"{reg}` prefix, `a`–`z`, `A`–`Z` append, `"_` black hole |
| Marks | `m{a-z}` set · `'{a-z}` line · `` `{a-z} `` position · `''` last jump |
| Macros | `q{a-z}` record / stop · `@{a-z}` play · `@@` repeat |
| Insert keys | printable text, Enter, Backspace, Delete, Tab, arrows, Home/End, `Ctrl-W` (delete word), `Ctrl-U` (delete to line start) |
| Visual | motions extend · `o` swap ends · `d x c y s J > < ~ u U p :` |
| Windows | `:sp :vsp :only :close` · `Ctrl-W w h j k l s v c o` |
| `:set` | `number`/`nonumber`, `relativenumber`, `tabstop=N`, `shiftwidth=N`, `ignorecase`, `hlsearch`, `noh`, `expandtab` |

### Regular expressions

Search and `:s` share a small backtracking engine: literals, `.`, character
classes `[abc]` / `[^abc]` with ranges, anchors `^` `$`, quantifiers `* + ?`,
escapes `\w \W \d \D \s \S \t \n \\`. Everything else is literal (for example
`(` and `)` match themselves, so `/printf("items` works without escaping).

## Feature + compatibility matrix (honest gaps)

Compared with Vim 9.x, what cvi does and does not implement today:

| Area | Implemented in cvi | Not implemented (gap) |
| --- | --- | --- |
| Modes | normal, insert, visual char/line, command-line | replace mode (`R`), block-visual (`Ctrl-V`), select mode, Ex visual `gv` |
| Motions | full basic set, `f/t ; ,`, `%`, `{ }`, `* #`, marks, `''`, counts | `H M L`, sentence `( )`, `ge` only, `<C-o>/<C-i>` jump list, `[ ]` sections |
| Operators | `d c y > <`, `gu gU g~`, case ops in visual (`u U ~`), `J`, `r` | `=` (auto-indent), `gq` format, `!` filter, `gf` |
| Text objects | words, quotes, brackets, paragraphs | tags (`it`/`at`), sentences, `is`/`as` |
| Registers | unnamed, `a`–`z`, append `A`–`Z`, `_` black hole | numbered `0`–`9`, small-delete `-`, clipboard `+`/`*`, expression `=` |
| Undo | snapshot-based, grouped per command, `u`, `Ctrl-R` | undo tree (`g-`/`g+`), persistent undo file, time-based breaks inside insert |
| Search | `/ ? n N * #` with wrap, regex subset, match highlight | `?` and `/` registers (`@/`), offsets (`/pat/e`), `\< \>` word boundaries, `\1` backrefs, groups `\( \)`, alternation `\|` |
| Substitute | `:s` with ranges, `g`, `i`, `&`, alternate delimiter, count `:s/a/b/g` | `\1` group references, `\u \l` case modifiers in replacement, `:&`, `:~`, `:global`, `:vglobal` |
| Ex commands | file, buffers, splits, `:normal`, `:set`, `:d`, `:r`, `:>>`, `:<<` | mappings (`:map`), abbreviations, `:!shell`, `:make`, `:grep`, `:syntax on/off`, folding, `:tab*`, `:m`, `:t`, `:sort` |
| Buffers | multiple buffers, `:ls :b :bn :bp :bd`, splits with layout tree | tabs, buffer-local marks jump list, `:badd`, `:bunload` |
| UI | 256-color ANSI, line numbers, relative numbers, status line, cursor shape, scroll | truecolor (24-bit), color schemes, window separators, mouse, line wrapping (horizontal scroll instead) |
| Syntax | C-like, Python, JS/TS, JSON, Markdown, shell | other languages, user syntax files, full grammar (highlighting is line-based + small state) |
| Scripting | `--keys`, `:normal`, macros, `.` repeat | Vimscript, Lua/PCRE, a startup config file (`~/.cvirc` not implemented — options are set per session with `:set`) |
| Encodings | UTF-8 text, UTF-8-aware cursor movement, CRLF→LF on load, LF on save | other encodings, BOM preservation, binary / NUL bytes |
| Large files | line-based buffer, fine for 10k–100k lines | piece-table / mmap editing for very large files; very long lines are re-lexed on edit |
| Platforms | macOS arm64, Linux (x86_64 / arm64) | native Windows build (no C+ Windows toolchain yet) |

Correctness limits worth knowing: cursor positions are byte offsets kept on
UTF-8 code-point boundaries; wide (CJK) glyphs count as one cell; the
`--keys` scripted input cannot express a literal `\x00` byte in a searched
file; `:set` options are session-only.

## How it works

| File | Responsibility |
| --- | --- |
| `src/cvi_util.hp` | constants, growable `BStr`, UTF-8 cursor helpers, key encoding/decoding for macros and `--keys` |
| `src/cvi_regex.hp` | backtracking regex engine (compile + match + line search) |
| `src/cvi_buf.hp` | line buffer, insert/delete/join, file load/save, snapshot undo/redo, marks, syntax-state cache |
| `src/cvi_syntax.hp` | per-line tokenizer for six languages + cached state across lines |
| `src/cvi_editor.hp` | modes, motions, operators, text objects, registers, visual mode, ex commands, macros, dot repeat, window layout tree |
| `src/cvi_render.hp` | cell grid → ANSI 256-color screen, status/bottom lines, plain-screen interpretation |
| `src/cvi_term.hp` | termios raw mode, alternate screen, SIGWINCH, escape-sequence/UTF-8 key decoder, interactive loop |
| `src/main.cp` | CLI, scripted mode, `--selftest`, `--bench` |
| `tools/ansi2png.py` | renders `--dump-screen` output to PNG via headless Chrome (used for the screenshots) |

Every module compiles in C+'s default checked mode (no `--legacy-c`): dynamic
memory uses `malloc`/`free` with `CPLUS_NULLABLE` annotations on nullable
fields, fixed arrays are indexed with code-enforced bounds, and the terminal
struct is managed by an explicit enter/leave pair.

## Tests

```sh
python3 -m pytest tests/cvi -q          # 90 end-to-end tests
scripts/test-all.sh cvi                 # same, through the repo runner
```

- `tests/cvi/test_cvi.py` — 90 tests: golden key transcripts for every motion,
  operator and text object; registers/marks/undo/redo/macros; search and
  substitute; ex commands and file round-trips; buffers and splits; rendered
  screen and ANSI syntax-color assertions; negative tests (bad commands, bad
  regexes, empty registers, unwritable paths, fuzz keys); a 50,000-line
  open/edit/save test; and 9 interactive pseudo-terminal sessions (typing keys,
  arrow keys, cursor shapes, resize, terminal restore on exit and SIGTERM).
- Built-in: `./bin/cvi --selftest` runs 115 internal unit checks (regex,
  motions, operators, text objects, search, substitute, undo, registers,
  marks, syntax tokenizer, splits, rendering).

## Benchmarks

Measured on this Apple Silicon MacBook Pro (arm64, macOS 27.2.0), release
binary 219,552 bytes — full table and raw run in
[`benchmarks/cvi/results.md`](../../benchmarks/cvi/results.md).

| Measurement | Result |
| --- | --- |
| `ed_init` + load a 10,000-line file | 0.717 ms per open |
| Motion dispatch (200 `j`/`k` per iteration) | 7.67 µs per iteration (~26 M keys/s) |
| Insert 40 characters + Esc | 16.19 µs (~2.47 M chars/s) |
| Full 120×40 frame render with syntax highlight | 136.69 µs → **7,316 fps** |
| `n` next-match on 10,000 lines (worst-case wrap) | 9.83 ms |
| `:%s/line/LINE/g` on 2,000 lines (+undo/undo) | 3.27 ms |
| Save 10,000 lines | 18.16 ms |
| Spawn → open 10,000 lines → quit | **6.85 ms** median (Vim 9.2 `-u NONE -es`: 24.98 ms) |
| Open → append line → `:wq` (10,000 lines) | **30.53 ms** (Vim 9.2 `-es`: 41.95 ms) |

Reproduce: `cd benchmarks/cvi && python3 bench.py`.

## Screenshots

| | |
| --- | --- |
| ![main](../../docs/screenshots/cvi/main.png) | ![search](../../docs/screenshots/cvi/search.png) |
| Normal mode, relative line numbers, C+ highlighting | `/items` search with match highlight |
| ![visual](../../docs/screenshots/cvi/visual.png) | ![split](../../docs/screenshots/cvi/split.png) |
| Visual-line selection in Markdown | Vertical split of two files |
| ![insert](../../docs/screenshots/cvi/insert.png) | |
| Insert mode with `[+]` modified badge | |

Screenshots are generated from real `cvi --dump-screen` output (see
`tools/ansi2png.py`) — the same bytes the editor writes to a terminal.
