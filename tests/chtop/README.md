# chtop tests

End-to-end tests for the chtop process monitor. They build the binary if it is
missing and exercise both the non-interactive modes and the live TUI (through a
real pseudo-terminal).

```sh
python3 -m unittest tests/chtop/test_chtop.py -v
```

or through the root runner:

```sh
scripts/test-all.sh chtop
```

Coverage (18 tests):

- CLI: `--version`, `--help`, `--selftest` (42 internal checks: formatters,
  state labels, sort keys, filter matching, signal names, JSON escaping,
  Linux `/proc` stat + meminfo parsers, sort/filter/tree ordering)
- snapshot frame layout (dimensions, header summary, column headings, footer)
- a freshly spawned process appears in the table and in `--json` with the
  documented fields; system summary is populated (load, cpu, cores, memory,
  uptime, task counts)
- sorting (`pid`, `mem`, `threads`, `name` + `--reverse`), filtering by
  command/user/pid, `--user`, empty-result message
- process tree view: parent before child, depth increases, root at depth 0
- thread view (`--threads PID` plain + JSON) against a multi-threaded Python
  process, unique thread ids, error for a missing pid
- `--send-signal` (TERM, KILL, JSON output) against a spawned `sleep`, and the
  negative paths (unknown signal, missing pid, pid 0)
- multi-frame live capture (`--frames 3`), tiny dimensions clamp gracefully,
  invalid option/sort values exit 2
- interactive TUI in a pty: initial frame, alternate-screen leave + exit 0 on
  `q`, sort menu, help overlay, tree toggle, `+`/`-` delay, filter prompt +
  clear, thread view toggle, signal menu (SIGTERM) killing a spawned process,
  arrow/PgUp/PgDn/Home/End navigation, and the non-tty rejection message

No network is used; every spawned helper process is killed in a `finally`
block.
