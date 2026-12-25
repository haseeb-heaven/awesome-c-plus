# cawk tests

End-to-end tests for the C+ `cawk` port of Blood `bawk`.

```sh
python3 -m pytest tests/cawk -q
# or directly:
python3 tests/cawk/suite.py
```

- `suite.py` — end-to-end CLI cases (stdout bytes + exit codes) against the built binary.
- `differential.py` — byte-for-byte comparison with the Blood original when it is available
  (default `~/.capy/work/blood-bin/bawk-0.1.3/bawk`; override with the `CAWK_BLOOD` env var).
- `test_cawk.py` — pytest entry points; builds `apps/cawk/bin/cawk` via
  `apps/cawk/build.sh` if it is missing.
Cawk's AWK subset and diagnostics are documented in apps/cawk/README.md.