# catatui tests

End-to-end tests that build the C+ binary (if not already built) and exercise it
through its CLI (headless snapshots, layout solver, event decoder, ANSI output,
benchmark) and a real pseudo-terminal.

```sh
python3 -m unittest tests/catatui/test_catatui.py -v
```

Coverage (60 tests):

- `render-frame` / `snapshot` geometry, determinism, and all 14 demo screens
  (dashboard, gallery, colours, layout, barchart, sparkline, table, list, tabs,
  gauge, calendar, canvas, chart, inline)
- content snapshots for every demo: palette/modifier/rich-text showcase,
  constraint labels and flex names, grouped bar charts, sparklines, table
  headers and selection, list + input field, tab bodies, gauge/line gauge +
  throbber, calendar month and events, braille canvas (200+ braille cells),
  chart axes/ticks/legend, inline viewport scrollback
- every widget via `widget NAME`: block borders + title alignment, paragraph
  wrap/alignment, list stateful scroll + highlight, table constraint columns +
  selection, tabs highlight, gauge ratios, bar chart groups, sparkline blocks,
  scrollbar thumb movement, clear/spacer, text spans, colours (256/RGB SGR),
  canvas braille, chart, calendar (highlight style), throbber frame cycling,
  line gauge, tree expand/collapse + hidden subtree, input field + reversed
  cursor
- layout solver: Fill rounding/overlap, Length/Max/Fill, Percentage/Ratio/Min/
  Max/Length/Fill weights, spacing, margins, flex start/end/center/space-around/
  legacy, validation errors
- events: CSI/SS3 arrows, modifiers, F1–F12, Tab/Shift-Tab, Enter, Backspace,
  Ctrl-C/D, UTF-8, Alt+char, SGR mouse down/up/drag/scroll/buttons, focus,
  bracketed paste, incomplete sequences
- ANSI: cursor positioning + SGR escapes, 16/256/RGB colours and modifiers,
  diff stream smaller than a full redraw
- interactive pty runs: dashboard/gallery, arrow keys, `g` / `Tab` screen
  switches, `Tab` cycling into the canvas demo, typing into the list demo input
  (including UTF-8 cursor), `l` on the tabs demo switching to Metrics, inline
  viewport mode (no alternate screen), `q` / Ctrl-C quit, and the RAII guard
  restoring cursor + alternate screen
