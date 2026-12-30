# devbox tests

End-to-end tests for the Modern C+ `devbox` port of Goose devbox.

```sh
python3 -m pytest tests/devbox -q
```

`test_devbox.py` builds `apps/devbox/bin/devbox` through `apps/devbox/build.sh` when it is
missing, then drives the CLI and asserts stdout bytes, stderr and exit codes:

- help text, self tests, unknown command handling
- known 64-bit Goose hash vectors (empty, short, multi-word, >24-byte inputs)
- base64 encode/decode round-trips (including UTF-8) and invalid input errors
- UUID v4 format, count clamping, v7 format, monotonic ordering and current timestamp
- password length, charset (`--no-symbols`), entropy line and color output
- file statistics (text, empty, non-ASCII, missing file)
- demo output and ANSI colors
- optional byte-for-byte differential comparison against the Goose original when it is present at
  `~/.capy/work/goose-bins/devbox-macos-arm64`
