# cfd tests

End-to-end tests for the C+ `cfd` port of Blood `bfd`.

```sh
python3 -m pytest tests/cfd -q
```

The 116 cases live in the shared shell suite `../cli-ports/run_cli_tests.sh`; `test_cfd.py`
runs it with `ONLY=cfd` over the fixture tree in `tests/cli-ports/fixtures/tree` and asserts
every check passes. It builds `apps/cfd/bin/cfd` if missing.
