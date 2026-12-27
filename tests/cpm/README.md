# cpm tests

End-to-end tests for `apps/cpm`, written with pytest and the Python standard
library. They build the release binary on first use, create throwaway package
trees, publish them into local registries (or serve a registry over loopback
HTTP), and drive the real `cpm` binary as a subprocess.

```sh
python3 -m pytest tests/cpm -q      # 36 tests, ~4 s
scripts/test-all.sh cpm             # repository runner
apps/cpm/bin/cpm --selftest         # 19 built-in assertions
```

Zero network beyond 127.0.0.1; no external services or fixtures.

## What is covered

| Area | Tests |
| --- | --- |
| CLI surface | `--help`, `--version`, unknown command/option, `--selftest` (TAP, 19 checks) |
| Init | manifest + starter source, default and explicit names, refusing to overwrite |
| Pack | tarball contents (manifest, src, include, README, LICENSE; stray files excluded), sha256, deterministic repack |
| Publish | local registry index creation, multiple versions, integrity hashes, rejecting HTTP registries |
| Resolve | manifest hash in lockfile, transitive diamond, highest-version selection, backtracking to a lower version, 7 semver range forms, 0.x caret semantics, deterministic rewrite, `lock` alias |
| Errors | version conflict (exit 3, names packages/ranges), missing package, failed `add` restores the manifest |
| Install | fetch + SHA-256 verify + unpack, manifest consistency, install stamps, cached vs `--force`, generated `vendor/cpm_deps.h` and `vendor/cpm_flags.txt` |
| Security | tampered registry tarball rejected (exit 4, nothing unpacked/cached), tampered lockfile integrity rejected |
| Offline / frozen | offline install from cached tarballs, cache miss (exit 5), offline without lock rejected, `--frozen` stale-lock rejection, normal auto re-resolve |
| Registries | local directory, manifest `registry`, `$CPM_REGISTRY`, HTTP registry with Content-Length, chunked index, HTTP failure reporting |
| List / outdated / explain | text and JSON output, install status, outdated detection + update after re-resolve, dependency tree, per-package constraints |
| Add / remove | default `^latest` range, explicit range, `--no-install`, remove re-resolves and prunes vendor, removing the last dependency needs no registry |
| Build integration | compiles and runs a C+ program including `vendor/cpm_deps.h` and the dependency header |

## Negative tests

Version conflicts, missing packages, tampered tarballs, tampered lockfile
hashes, offline cache misses, stale lockfiles under `--frozen`, unsafe HTTP
publishing, removing a non-dependency, explaining a package not in the graph,
and unknown commands/options are all asserted to fail with the documented
message and exit status rather than crash or silently succeed.
