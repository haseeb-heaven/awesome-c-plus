# ccoreutils tests

End-to-end tests for the 30-utility multicall binary `apps/ccoreutils/bin/ccoreutils`.

```sh
python3 -m pytest tests/ccoreutils -q
# or through the repo-wide runner
scripts/test-all.sh ccoreutils
```

The suite builds the binary with `apps/ccoreutils/build.sh` when it is missing, then runs
the real binary as a subprocess for every case:

- **Unit**: per-utility flag behaviour on small fixtures (`ls`, `cat`, `cp`, `mv`, `rm`,
  `mkdir`, `touch`, `head`, `tail`, `wc`, `sort`, `uniq`, `cut`, `tr`, `tee`, `stat`,
  `chmod`, `find`, `xargs`, `sha256sum`, `base64`, `printf`, `seq`, `date`, `sleep`,
  `env`, `ln`, `readlink`, `du`, `df`).
- **Golden**: byte-for-byte comparison against the host's system tools where a common
  output format exists (`cat`, `head`, `tail`, `wc`, `sort`, `uniq`, `cut`, `tr`,
  `seq`, `base64`, `sha256sum` vs `hashlib`), on temporary fixtures.
- **Integration / end-to-end**: multicall dispatch through symlinks, pipelines
  (`find | xargs`, `tee` fan-out), cross-device-safe `mv`, recursive `cp`/`rm`/`chmod`,
  `find -delete`/`-exec`, `sha256sum -c` round-trips.
- **Negative**: missing files, illegal options (exit 2), invalid modes/lists/expressions,
  refused `rm /`, invalid base64, invalid numeric `printf`/`sort` inputs, exit-code
  propagation through `env` and `xargs`.

Formatting and behaviour depend slightly on the host (macOS BSD vs GNU coreutils), so
golden checks that compare against the system tool only assert where the system tool
supports the same flag; all deterministic expectations are also asserted directly.
Requires Python 3 and pytest; no network access.
