# cjq tests

End-to-end tests for the C+ `cjq` port of Blood `bjq`.

```sh
python3 -m pytest tests/cjq -q
# or directly:
python3 tests/cjq/suite.py
```

- `suite.py` — end-to-end CLI cases (stdout bytes + exit codes) against the built binary.
- `differential.py` — byte-for-byte comparison with the Blood original when it is available
  (default `~/.capy/work/blood-bin/bjq-0.1.2/bjq`; override with the `CJQ_BLOOD` env var).
- `test_cjq.py` — pytest entry points; builds `apps/cjq/bin/cjq` via
  `apps/cjq/build.sh` if it is missing.
The supported jq query subset and options are listed in apps/cjq/README.md.