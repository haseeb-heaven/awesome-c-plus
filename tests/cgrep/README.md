# cgrep tests

End-to-end suite for the C+ cgrep port, moved from the c-plus repository's
`app/tests/run_cli_tests.sh`. The suite drives the real cgrep, cfd and cdu
binaries over a fixture tree (hidden files, ignore rules, symlinks, FIFOs,
binary data, sparse sizes) and checks exact stdout bytes, exit codes and error
messages.

```sh
python3 -m unittest tests/cgrep/test_cgrep.py -v
```

The suite builds any missing cli-devtools port and links the three binaries
into a temporary `CLI_BIN_DIR`.
