# cplusdb tests

```sh
python3 -m pytest tests/cplusdb -q
```

`test_cplusdb.py` builds `compilers-infra/cplusdb/bin/cplusdb` through `build.sh`
if needed and then drives the real binary with fresh processes (so every step
also proves the state was persisted in the `.cdb` file). 30 tests cover:

* `init`, `set` (inline, multi-line, binary `--from-file`), `rm`, `unstage`, `status`
* `commit`, `log` / `log --oneline`, `show <commit> [key]`
* `diff` (working tree vs HEAD, commit vs commit, line diff contents)
* `branch`, `checkout` (with dirty-stage refusal and `--force`), `branch -d`
* `merge`: fast-forward, clean three-way (including delete + add), content
  conflict report, modify/delete conflict, refusal on a dirty stage
* `restore` (whole tree and single key), `compact`, `verify` (incl. injected corruption)
* short-sha resolution, the interactive shell (quotes, errors) and CLI usage errors

No network access is required; all databases live in pytest `tmp_path` folders.
