# cdu tests

End-to-end tests for the C+ `cdu` port of Blood `bdu`.

```sh
python3 -m pytest tests/cdu -q
```

The 106 cases live in the shared shell suite `../cli-ports/run_cli_tests.sh`; `test_cdu.py`
runs it with `ONLY=cdu` over the fixture tree in `tests/cli-ports/fixtures/tree` and asserts
every check passes. It builds `apps/cdu/bin/cdu` if missing.
