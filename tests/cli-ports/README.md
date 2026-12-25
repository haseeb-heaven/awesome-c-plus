# cli-ports tests (shared shell suite for cgrep, cfd, cdu)

`run_cli_tests.sh` is a 323-check end-to-end suite for the three search/traversal ports over a
real fixture tree (hidden files, ignore rules, symlinks, hardlinks, FIFOs, Unix sockets, empty
files and directories, binary data, symlink loops, long lines/options, permission failures,
dangling links and sparse size units). It checks exact stdout bytes, sorted output, exit codes
and error messages.

```sh
sh tests/cli-ports/run_cli_tests.sh            # all three tools
ONLY=cgrep sh tests/cli-ports/run_cli_tests.sh  # one tool (also ONLY=cfd, ONLY=cdu)
python3 -m pytest tests/cli-ports -q           # all three via pytest
```

Binaries default to `apps/<tool>/bin/<tool>` (override the parent with `CLI_BIN_DIR`).
