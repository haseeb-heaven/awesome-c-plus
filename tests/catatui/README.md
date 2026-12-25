# catatui tests

End-to-end tests that build the C+ binary (if not already built) and exercise it
through its CLI and a real pseudo-terminal.

```sh
python3 -m unittest tests/catatui/test_catatui.py -v
```

Coverage:

- `snapshot` dimensions and border geometry for several sizes
- live dashboard content (block, paragraph, list, gauge, sparkline, table)
- determinism and frame-to-frame change
- gallery screen renders every widget
- `ansi` mode emits cursor positioning and SGR colour escapes
- `bench` mode reports a smaller diff stream than a full redraw
- argument validation and non-tty `demo` rejection
- interactive `demo` in a pty: alt-screen enter, live frames, `g` gallery toggle,
  `q` quit, and RAII guard restoring cursor + alternate screen
