# cvi tests

End-to-end tests for `apps/cvi` (the Vim-inspired modal editor). Every test
builds the real binary if it is missing and drives it:

- **scripted** tests run `cvi --keys <keys> --dump-buffer|--dump-status|--dump-screen-plain|--dump-screen file`
  and assert the resulting buffer, cursor, messages and rendered screen;
- **interactive** tests attach `cvi` to a pseudo-terminal (`pty`) and type
  escape sequences like a person would, then check the saved file and the
  terminal restore sequence.

## Run

```sh
# from the repository root
python3 -m pytest tests/cvi -q
# or through the repo runner
scripts/test-all.sh cvi
# or with the standard library only
python3 -m unittest discover -s tests/cvi -t tests/cvi -p 'test_*.py'
```

The build uses `$CPLUS` when set, otherwise `~/.capy/work/cplus-sdk/bin/c+`,
otherwise `c+` on `PATH`.

## Coverage (94 tests)

| Class | What it covers |
| --- | --- |
| `TestCli` | `--version`, `--help`, `--selftest` (115 in-binary checks), bad options, bad `--size`, missing `--keys-file`, non-tty refusal |
| `TestMotions` | `hjkl`, counts, `w b e W E`, `0 ^ $`, `gg G :N`, `f F t T ; ,`, `%`, `{ }` |
| `TestOperators` | `d c y` + motions, `dd cc yy`, `D C x X r ~ J >> << p P`, text objects `iw aw i" i( a( i[ i{ ip`, visual `v` / `V` |
| `TestRegistersMarksUndo` | named/append/black-hole registers, marks `'a` `` `a `` `''`, undo/redo, undo grouping, `.` repeat, macros `q`/`@` |
| `TestSearchSubstitute` | `/ ? n N`, regex classes/anchors, `*`, `:s/` with ranges, `g`/`i`, `&` replacement, alternate delimiters, errors leave the buffer untouched, `:normal` |
| `TestExAndFiles` | `:w :wq :q :q! :w file :e :e! :r :ls :bd :bnext :ba`, CRLF normalisation, modified flag, `--keys-file`, `--write-to` |
| `TestBuffersAndSplits` | `:sp :vsp :only`, `Ctrl-W w h`, split screen output (both panes rendered) |
| `TestRenderingAndSyntax` | line numbers, relative numbers, `~` rows, status line, mode labels, ANSI syntax colors for C/Python/JSON/Markdown/Shell, search and visual highlights, horizontal scroll, tiny terminals |
| `TestNegative` | unknown ex commands, invalid regex/search, empty-register paste, undo at oldest, `:bd` on modified buffer, unset marks, unknown `:set` option, random key fuzz |
| `TestUtf8` | multibyte insert, character-wise delete, change a word containing UTF-8, character-based cursor columns |
| `TestLargeFile` | 50,000-line file open → edit → save, 20,000-character line edit |
| `TestInteractivePty` | insert/save/quit, Esc + cursor shapes, arrow keys, `ZZ`, `:q!`, search + change, visual delete, terminal restore on exit and on SIGTERM, resize redraw |
