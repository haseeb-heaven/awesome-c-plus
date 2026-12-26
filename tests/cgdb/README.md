# cgdb tests

End-to-end tests for the cgdb debugger frontend. They build the C+ binary when
needed, compile two small C fixtures with the host compiler (`cc`) and drive
the real debugger through its CLI, batch/JSON modes, UI snapshot mode and a
pseudo-terminal (TUI) session. No network is used.

```sh
python3 -m unittest tests/cgdb/test_cgdb.py -v
# or
python3 -m pytest tests/cgdb
# or through the repository runner
scripts/test-all.sh cgdb
```

Requirements: macOS or Linux with LLDB (with its embedded Python), Python 3,
and a C compiler for the fixtures. Typical run time is 15–60 s depending on
machine load (each LLDB session takes ~0.5–4 s to start).

## Coverage (35 tests)

**CLI contract (`CgdbCliTests`)** — `--version`, `--help`, unknown option
(exit 2), no program, missing program file, bad `--size`, bad `--ui-pane`, bad
`--timeout`, missing command file, missing `-ex` argument.

**Selftest (`CgdbSelftestTests`)** — the binary's own `--selftest` (22 unit
checks + 15 live LLDB checks) must exit 0 with no failures.

**Debugger workflow (`CgdbBatchTests`, JSON mode)**

- full workflow: `break add`, `run`, `locals`, `print a + b`, `set s = 100`,
  `memory &a 4`, `backtrace`, `next`, `registers`, `register pc`,
  `disassemble add`, `threads`, `continue`, `status` — asserting stop
  location, values, captured program output, register/memory formats.
- stepping: `step` into a callee from a call site, `step` inside it, `finish`
  back to the caller, `backtrace` frame list.
- breakpoint management: function breakpoint, `file:line` breakpoint, listing
  with hit counts, `disable`/`enable`, `tbreak` (one-shot), `delete <id>`,
  `delete all`.
- breakpoint by source line hit count.
- program arguments and captured stdout (`arg:hello`, `12`).
- a second fixture (different file/function names) to prove nothing is
  hard-coded to the first fixture.
- command file (`--command-file`) with comments, and plain-text batch output.
- `list` (current line window and explicit `list 10 4` window).
- `help`.
- negative paths before `run`: `step`, `continue`, `locals`, `print`,
  unknown command, `break` with no argument, `delete 99`, `enable 99`,
  `memory`, `frame 1`, `disassemble <unknown>`, `kill`.
- negative paths while stopped / after exit: `frame 99`, null-address memory,
  bad memory unit/count, unknown register, unknown variable expression,
  `break file:0`, pending breakpoint for a line that does not exist, `step`
  after the program exited.

**UI snapshots (`CgdbUiSnapshotTests`, `--dump-ui`)** — frame geometry and
`help` pane at 100×28; locals; registers; stack; breakpoints; memory; full
disassembly; a narrow 64×18 frame; the pre-run frame (source of `main()` shown
through the `lookup` request, header says "not started").

**Interactive TUI (`CgdbTuiTests`, real pseudo-terminal)** — full session:
press `b` (breakpoint on the cursor line), `r` (run → stop), `n`, `n` (step),
`3` (registers pane), `:` prompt → `print x`, `c` (continue to exit), `q`
(quit); asserts alt-screen enter/leave, breakpoint message, stop locations,
register values, prompt result, program output and exit code 0. Plus the help
pane + `Ctrl-C` quit, and an error shown for a command that cannot run
(`step` before `run`).
