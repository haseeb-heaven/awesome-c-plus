# ctools tests

End-to-end tests for the C+ `ctools` port of Blood `blood-tools`.

```sh
python3 -m pytest tests/ctools -q
# or directly:
python3 tests/ctools/suite.py
```

- `suite.py` — end-to-end CLI cases (stdout bytes + exit codes) against the built binary.
- `differential.py` — byte-for-byte comparison with the Blood original when it is available
  (default `~/.capy/work/blood-bin/blood-tools-0.2.1/blood-tools`; override with the `CTOOLS_BLOOD` env var).
- `test_ctools.py` — pytest entry points; builds `apps/ctools/bin/ctools` via
  `apps/ctools/build.sh` if it is missing.
Covers init/shims/unshim/status including running generated shims and fallback.