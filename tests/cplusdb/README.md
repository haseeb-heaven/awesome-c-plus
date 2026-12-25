# cplusdb tests

```sh
python3 -m pytest tests/cplusdb -q
```

`test_cplusdb.py` builds `apps/cplusdb/bin/cplusdb` through `build.sh` if
needed and drives the real binary with fresh processes (`cplusdb COMMAND DB`),
so every step also proves the state persisted in the `.cdb` file.

23 end-to-end tests cover the BloodDB-compatible CLI:

* `init`, exit codes and structured stderr diagnostics
* `put` JSON/text/bytes (`--stdin`, `--file`, `--type`), verbatim JSON bytes,
  duplicate-key/limit/id validation, `get` + `--raw` + `--rev`
* `delete` tombstones, `history`, `restore --rev`, revision bounds
* `status`, `log` (parents, `--branch`, `--limit`)
* `snapshot create/list/drop`, `branch create --snapshot/--from`, `branch list/drop`,
  `use`, scoped `--branch` writes, `--commit` views
* `diff` on branches/snapshots/commits with `--values` and `--prefix`
* `merge`: field-level JSON merge, dry run, conflict exit 5, `--resolve`,
  `--ours`/`--theirs`, nested conflict, ambiguous base, `--if-source`/`--if-head`
* `get-many` explicit/prefix branch rows, tombstones, limit and validation
* BM25 `search` parity against an independent Python oracle, prefix, snapshot,
  `--at` revision ceiling, limits
* `batch` stream with inline errors and `batch --atomic` all-or-nothing rollback
* `scan`, `export --all-revisions`, `import --id-field` with prefix error report
* `compact --output`, `--keep-last` retention, `ERR_PINNED`, `ERR_HISTORY_PRUNED`
* `verify` and corruption detection (exit 4)

No network access is required; all databases live in pytest `tmp_path` folders.
