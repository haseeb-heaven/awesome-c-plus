# cgrep tests

End-to-end tests for the C+ `cgrep` port of Blood `bgrep`.

```sh
python3 -m pytest tests/cgrep -q
```

The 101 cases live in the shared shell suite `../cli-ports/run_cli_tests.sh`; `test_cgrep.py`
runs it with `ONLY=cgrep` over the fixture tree in `tests/cli-ports/fixtures/tree` and asserts
every check passes. It builds `apps/cgrep/bin/cgrep` if missing.
