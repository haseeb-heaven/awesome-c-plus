# ctmux tests

End-to-end tests for the ctmux terminal multiplexer. They build the binary if
it is missing and drive the real `ctmux` executable, including attach/detach,
copy mode, resize and key bindings through a real pseudo-terminal.

```sh
python3 -m unittest tests/ctmux/test_ctmux.py -v
```

or through the root runner:

```sh
scripts/test-all.sh ctmux
```

Coverage (17 tests):

- CLI: `--version`, `--help`, `keybindings`, `--selftest` (36 internal checks:
  VT parser, scrollback ring, search, layout tree, key bindings, UTF-8, base64)
- session lifecycle: detached create, `ls`, `list-windows`, `list-panes`,
  duplicate/invalid names, kill-session, kill-server, rename-session
- `send-keys` key names (Enter, C-c, arrows) plus `capture-pane` (screen and
  scrollback) and `capture-screen` (composited frame)
- splits (vertical/horizontal), pane cycling/kill, windows create/select/rename/kill
- pty-driven attach: live typing, second attach refused, detach with prefix+d,
  session survives detach, reattach redraws the previous output
- prefix key bindings in a pty: help overlay, `%`/`"` splits, `c`/`n`/`p`/`1`
  windows, `,` rename prompt, `x` pane kill, `&` window kill, arrow/l/o pane
  selection, `z` zoom, `d` detach
- copy mode: `[` enters, `/` searches the scrollback, `n` repeats, `y` yanks a
  line to the clipboard via OSC 52, `q` leaves
- live resize through SIGWINCH updates the pty geometry
- negative paths: unknown command/option, operations on a missing session,
  isolated socket directories

Every test sets `CTMUX_TMPDIR` to a temporary directory, so runs never touch a
real tmux/ctmux session and use no network.
