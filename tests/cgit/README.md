# cgit tests

End-to-end, integration, negative and git-interoperability tests for `cgit`.

```sh
python3 -m pytest tests/cgit -q
# or
bash scripts/test-all.sh cgit
```

The suite builds `apps/cgit/bin/cgit` with `apps/cgit/build.sh` when the binary is missing.

| File | Covers |
| --- | --- |
| `test_cli_basics.py` | `--help`, `--version`, `--selftest`, unknown commands/options, running outside a repository, `-C`, bare `init` |
| `test_core.py` | `init`, `add`, `status` (long + `--porcelain`), `commit`, `log`, `diff`, `show`, `rm`, `restore`, `reset`, `branch`, `checkout`, `switch`, `tag`, `cat-file`, `rev-parse`, `ls-files`, `hash-object`, `fsck`, `.gitignore`, executable bits, negative cases |
| `test_history.py` | fast-forward, three-way merges, add/add, modify/delete and binary conflicts, conflict markers, staged 1/2/3 entries, resolution + merge commits, dirty-worktree refusals, unrelated histories |
| `test_transport.py` | local/`file://` clone, `remote`, `fetch`, `pull` (fast-forward, merge, conflict), `push` (new branch, up-to-date, non-fast-forward rejected, `--force`, non-bare refusal, HTTP refusal), smart HTTP clone against `git http-backend` served on localhost |
| `test_interop.py` | cgit repositories verified by real `git` (`fsck --full --strict`, `log`, `status`, `ls-files`, `clone`, tag objects) and real `git` repositories read by cgit, including packed objects after `git gc --aggressive`, merge-conflict fixtures created by git and resolved by cgit, and the reverse |

All tests are offline: the smart-HTTP test starts a local `git http-backend` on `127.0.0.1` and talks to it over loopback.
