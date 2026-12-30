# sysmon tests

End-to-end tests for the Modern C+ `sysmon` port of Goose sysmon.

```sh
python3 -m pytest tests/sysmon -q
```

`test_sysmon.py` builds `apps/sysmon/bin/sysmon` through `apps/sysmon/build.sh` when it is
missing, then verifies:

- exact `--test` self-test output
- `--once` summary: line structure, CPU/memory/swap/disk/process values and ranges
- `--ansi-dump`: replays the TrueColor ANSI stream into a 96×28 grid and checks every panel,
  header, status bar, block characters, sparkline glyphs and Cyber Dark palette SGR codes
- a live pseudo-terminal session: alternate screen, title, theme toggle (`t` → Nord), sort key
  (`c`), pause (`p`), quit (`q`), exit status 0 and terminal restore
- non-TTY invocation without flags returns exit code 1 with a helpful message
- optional differential `--test` comparison against the Goose original when it is present at
  `~/.capy/work/goose-bins/sysmon-macos-arm64`
