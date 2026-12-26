# crsync tests

End-to-end, integration and protocol-level tests for `apps/crsync`.

```sh
# from the repository root
python3 -m pytest -q tests/crsync
# or through the shared runner
scripts/test-all.sh crsync
```

The suite builds `apps/crsync/bin/crsync` (via `apps/crsync/build.sh`) if the
binary is missing, then drives the real executable. Zero network access: the
ssh transport tests use a local `ssh` stand-in script that ignores the host name
and runs the remote command on this machine, and the protocol tests write
frames straight into `crsync --server`'s stdin.

Coverage (44 tests):

- **CLI**: `--help`, `--version`, `--selftest` (29 unit checks), usage errors,
  invalid `--block-size`, missing source.
- **Local sync**: whole tree byte-for-byte, perms + mtimes, default modes,
  trailing-slash semantics, single-file target names, multiple sources,
  symlink policy, empty files, spaces/unicode names.
- **Delta**: identical rescan (no data), same-size mutation, append, truncate,
  insertion shift, 8 MiB file efficiency (≤ 4 blocks literal), weak-checksum
  collision verified by SHA-256, `--checksum` vs quick check, `--whole-file`.
- **Flags**: `--dry-run` writes nothing, `--delete` (files + dirs, excluded
  paths protected), exclude globs/`**`/dir/path patterns, `--exclude-from`.
- **ssh transport**: push full + delta, pull full + delta, remote failure.
- **Protocol negatives** (`crsync --server` by hand): non-protocol input,
  `../` traversal, absolute path, hash mismatch (no temp left), invalid copy
  token, truncated stream, oversized frame header, remote error propagation,
  manual successful transfer with `--delete`/`--times`/`--perms`, and the server
  emitting only protocol bytes on stdout.

Unit-level checks that do not need the filesystem — SHA-256 vectors, rolling
checksum, block matching, glob matching, path validation and frame encoding —
run inside `crsync --selftest`.
