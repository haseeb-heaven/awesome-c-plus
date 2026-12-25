# catatui tests

End-to-end tests that build the C+ binary (if not already built) and exercise it
through its CLI and a real pseudo-terminal.

```sh
python3 -m unittest tests/catatui/test_catatui.py -v
```

Coverage (32 tests):

- `snapshot` dimensions and border geometry for several sizes
- live dashboard content (block, gauge, sparkline, table, list, paragraph)
- determinism and frame-to-frame change
- gallery screen renders every widget (tabs, paragraph, block styles, list,
  table, gauge, barchart, sparkline, scrollbar)
- `ansi` mode emits cursor positioning and SGR colour escapes
- `bench` mode reports a smaller diff stream than a full redraw
- `layout` constraint solver: Fill rounding/overlap, Length/Max/Fill,
  Percentage/Ratio/Min/Max/Length/Fill weights, spacing, margins, flex
  start/end/center/space-around/legacy, validation errors
- `events` decoding: CSI/SS3 arrows, modifiers, function keys, Tab/Shift+Tab,
  Enter, Backspace, Ctrl-C/D, UTF-8, Alt+char, SGR mouse down/up/drag/scroll,
  focus, bracketed paste, incomplete sequences
- per-widget render checks via `widget NAME`: block borders + title alignment,
  paragraph wrap/alignment, list stateful scroll + highlight, table constraint
  columns + selection, tabs highlight style, gauge ratios, bar chart groups,
  sparkline blocks, scrollbar thumb movement, clear and spacer
- argument validation, unknown widget/screen, and non-tty `demo` rejection
- interactive `demo` in a pty: alt-screen enter, live frames, arrow keys, `g`
  and `Tab` gallery toggles, `q` / Ctrl-C quit, and RAII guard restoring
  cursor + alternate screen
