# crsync — incremental file synchronization in Modern C+

`crsync` is an rsync-style file synchronizer written from scratch in Modern C+
(`c+` 0.3.3-alpha, default safe mode, `.cp` + `.hp`, C+ stdlib/C ABI). It sends
only the *differences* between a source and an existing destination:

- **Rolling weak checksum** (Adler-32 over bytes) scans the source in
  overlapping block windows.
- **SHA-256 strong block signatures** verify every candidate match, so two
  blocks with the same weak checksum are never confused.
- A **sender/receiver protocol** (`CRSYNC1`) streams block copies and literal
  runs over a pair of pipes: a local `fork()` for local transfers or `ssh` for
  remote transfers (`host:path`), **push and pull**.
- The receiver rebuilds each file in a temporary file, verifies the whole-file
  SHA-256, and renames it into place atomically.

It is a complete CLI tool: delta transfer, recursive trees, symlinks,
permissions and modification times, `--dry-run`, `--delete`, `--exclude`
patterns (`*`, `**`, `?`, `[set]`), `--exclude-from`, `--checksum`,
`--whole-file`, `--block-size`, `--stats`, `--selftest`, `--help`, `--version`.

![crsync terminal session: first sync, delta after a 64-byte edit, dry-run and --delete](../../docs/screenshots/crsync/session.png)

> Screenshot: [`docs/screenshots/crsync/session.png`](../../docs/screenshots/crsync/session.png)

## Why C+

- Single small binary (≈150 KB) with no runtime dependencies beyond libc.
- Deterministic RAII-style ownership in plain C ABI code; the C+ default safe
  mode adds runtime bounds / narrowing / null checks that caught real bugs
  while this project was being written (and are documented under "Compiler
  notes" below).
- The full protocol is length-prefixed and endian-defined, so the test suite
  can drive `crsync --server` byte-for-byte from Python.

## Build

Requires the C+ compiler 0.3.3-alpha (`scripts/bootstrap-toolchain.sh`).

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"

# macOS / Linux
apps/crsync/build.sh              # -> bin/crsync, dist/crsync-macos-arm64

# or through the repository script
scripts/build-all.sh crsync
```

Windows: `apps/crsync/build.ps1` builds `bin\crsync.exe` with a native `c+.exe`
once one is available (the v0.3.3-alpha release publishes macOS and Linux
tarballs only; the script is written against the same flags and has not been
executed on Windows). The protocol and path handling are POSIX (`fork`, `pipe`,
`mmap`, `utimensat`), so a Windows port needs a transport shim.

Release binary: `apps/crsync/dist/crsync-macos-arm64` (built with `--release`).

## Usage

```text
crsync [OPTIONS] SRC... DEST
crsync [OPTIONS] SRC... [user@]HOST:DEST      push over ssh
crsync [OPTIONS] [user@]HOST:SRC... DEST      pull over ssh
```

A trailing slash on a directory source copies its contents; without one the
directory itself appears under `DEST`. `DEST` is created if missing. A single
file source with a non-directory `DEST` syncs to that exact file name (rsync
behaviour).

### Options

| Option | Meaning |
| --- | --- |
| `-a, --archive` | `-r -l -t -p` |
| `-r, --recursive` | recurse into directories |
| `-l, --links` | copy symlinks as symlinks (otherwise skipped with a warning) |
| `-p, --perms` | preserve permission bits (otherwise files get `0644`, dirs `0755`) |
| `-t, --times` | preserve modification times (nanosecond precision) |
| `-n, --dry-run` | run the full protocol (signatures + delta) and report, write nothing |
| `--delete` | remove destination entries not present in the sources |
| `--exclude=PAT` | exclude paths; repeatable; `*`/`?` never cross `/`, `**` does |
| `--exclude-from=F` | read patterns from a file (one per line, `#` comments) |
| `-c, --checksum` | compare content via delta instead of the size+mtime quick check |
| `-W, --whole-file` | skip delta matching, resend whole files |
| `--block-size=N` | delta block size (`512`..`1048576`; default adaptive 4K/16K/64K) |
| `-e, --rsh=CMD` | remote shell command (default `ssh`) |
| `--rsync-path=CMD` | remote crsync binary (default `crsync`) |
| `--stats` | print transfer statistics (always printed unless `-q`) |
| `-v, --verbose` | list each file with literal / matched-byte breakdown |
| `-q, --quiet` | suppress non-error output |
| `-h, --help`, `-V, --version` | help / version |
| `--selftest` | built-in unit checks (SHA-256 vectors, rolling checksum, delta round-trips, globs, path safety, framing) |
| `--server [--sender]` | internal wire-protocol mode used by the transports |

Exit codes: `0` success, `1` transfer/runtime error, `2` usage error.

### Examples

```sh
# sync a directory tree (contents) into a destination
crsync -av ~/projects/site/ /backup/site/

# second run after editing one file: only the changed blocks go on the wire
crsync -av --stats ~/projects/site/ /backup/site/

# what would change, including deletions, without touching anything
crsync -avn --delete ~/projects/site/ /backup/site/

# excludes: globs, directories and paths
crsync -av --delete --exclude='*.tmp' --exclude='cache/' \
  --exclude='docs/private/*.md' ~/projects/site/ /backup/site/

# push / pull over ssh (remote binary on PATH or via --rsync-path)
crsync -av --delete ~/projects/site/ backup@nas:/srv/site/
crsync -av backup@nas:/srv/site/ ~/restore/site/
```

### Wire protocol (`CRSYNC1`)

Both sides exchange the 8-byte magic `CRSYNC1\n`, then length-prefixed frames
`[u8 type][u32 payload_len BE][payload]`. All integers are big-endian; strings
are `u16`-length-prefixed UTF-8; paths are relative to the transfer root and
validated by the receiver (no absolute paths, no `..`, no `.`/empty segments).

| Sender → receiver | Payload | Receiver → sender | Payload |
| --- | --- | --- | --- |
| `S_DIR` | path, mode, mtime_ns | `R_SKIP` | — (quick check matched) |
| `S_FILE` | path, size, mode, mtime_ns | `R_SIG` | block_size, count, count × (weak u32, len u32, sha256[32]) |
| `S_LINK` | path, target | `R_ACK` | — (file verified + renamed) |
| `S_LITERAL` | raw bytes (≤ 256 KiB) | `R_ABORT` | message string |
| `S_COPY` | block index, block count | `R_STATUS` | deleted, written, bytes_written |
| `S_END_FILE` | size, sha256[32] | | |
| `S_BYE` / `S_ERROR` | — / message | | |

Receiver-side guarantees: temp file `<dir>/.crsync.tmp.<pid>.<seq>` is removed
on any failure; a file is only renamed into place after size + SHA-256 match.

## Feature matrix

| Feature | Status | Notes |
| --- | --- | --- |
| Rolling weak checksum + SHA-256 block matching | ✅ | week-scan of source, strong-hash verification of every candidate |
| Delta for same-size mutation, append, truncate, insertion/shift | ✅ | tested for all four |
| Local transport (fork + pipes) | ✅ | same protocol path as ssh |
| ssh transport, push and pull | ✅ | tested via a local ssh stand-in; real ssh uses the same command line |
| Preserve permissions / modification times | ✅ | `-p`, `-t`; directories restored after children |
| Symlinks | ✅ | `-l`; otherwise skipped with a warning |
| `--dry-run` | ✅ | computes signatures and delta, writes nothing, reports deletions |
| `--delete` | ✅ | deletes files then empty dirs; excludes are protected |
| `--exclude`, `--exclude-from` | ✅ | `*`, `**`, `?`, `[set]`, trailing `/` = directory only |
| `--checksum` | ✅ | disables the size+mtime quick check (forces delta/content compare) |
| `--whole-file` | ✅ | resends whole files |
| `--stats`, `-v`, `-q` | ✅ | bytes sent/received, literal vs matched bytes |
| `--help`, `--version`, `--selftest` | ✅ | 29 self-checks |
| Atomic file replacement + whole-file SHA-256 verification | ✅ | temp + rename; aborts on mismatch |
| Path traversal protection | ✅ | receiver rejects absolute paths, `..`, `.`, empty segments |
| Multiple sources | ✅ | merged under one destination |

## Compatibility matrix (vs rsync 3.x / openrsync)

| rsync feature | crsync | Notes |
| --- | --- | --- |
| Local sync with delta | ✅ | same idea: receiver signatures → sender tokens |
| Push over ssh | ✅ | `HOST:DEST`; remote command `crsync --server` |
| Pull over ssh | ✅ | `HOST:SRC`; remote command `crsync --server --sender` |
| `-a` archive (`-rlpt`) | ✅ | `-o` (owner) and `-g` (group) are not applied |
| `--delete` | ✅ | files + empty dirs; `--delete-excluded` not implemented |
| `--exclude`, `--exclude-from` | ✅ | no `--include`, no `+`/`-` rules, no per-directory `.rsync-filter` |
| `--dry-run`, `-v`, `-q`, `--stats` | ✅ | `--progress` / itemized `-i` not implemented |
| `--checksum` | ✅ | whole-file content comparison via delta |
| `--whole-file` | ✅ | |
| `--block-size` | ✅ | no auto-tuning by file count beyond 4K/16K/64K |
| Hard links (`-H`), device/FIFO nodes | ❌ | special files are skipped with a notice |
| Owner/group preservation (`-o`, `-g`, `--chown`) | ❌ | permissions only |
| ACLs / xattrs / SELinux contexts (`-A`, `-X`) | ❌ | not preserved |
| Compression (`-z`) | ❌ | protocol is uncompressed |
| `--partial`, resume, `--inplace`, `--append` | ❌ | files are rebuilt in a temp file and renamed |
| Hardlink/partial-dir, `--backup`, `--compare-dest`, `--link-dest` | ❌ | |
| Bandwidth limit (`--bwlimit`), daemon mode (`rsync://`), modules | ❌ | transport is `ssh` only; no rsync daemon protocol |
| Windows native | ❌ | POSIX APIs (`fork`, `pipe`, `mmap`, `utimensat`); WSL2 or a shim needed |
| Memory profile | ⚠️ | sender and receiver `mmap` whole files; peak ≈ file size per side (fine for typical files, not for multi-GB) |
| Files > 4 GiB | ⚠️ | token literal lengths are `u32`; not exercised above 4 GiB |
| Default block size vs rsync | ⚠️ | 4K (<128 KiB), 16K (<8 MiB), 64K otherwise; fixed by `--block-size` |

## Tests

```sh
python3 -m pytest -q tests/crsync        # or: scripts/test-all.sh crsync
```

44 tests: CLI contract (help/version/selftest/usage errors), full-tree local
sync, permissions/times, symlink policy, trailing-slash semantics, multi-source,
single-file targets, delta correctness (same-size mutation, append, truncate,
insertion shift, big-file 8 MiB), weak-checksum collision verification, quick
check vs `--checksum`, `-W`, `--dry-run` no-write, `--delete` + exclude
protection, exclude patterns and `--exclude-from`, ssh push/pull (full + delta)
through a local ssh stand-in, remote failure reporting, and protocol-level
negative tests driven by hand at `crsync --server` (garbage handshake, `..`
traversal, absolute path, hash mismatch with no temp left, invalid copy token,
truncated stream, oversized frame, remote error).

Unit checks run inside the binary: `crsync --selftest` (SHA-256 FIPS vectors,
rolling-checksum step vs recompute, block-signature round-trips, glob matcher,
path validation, frame encoding — 29 checks).

## Benchmark

`benchmarks/crsync/bench.py` (median of 3, Apple M2 MacBook Pro, macOS,
`crsync 1.0.0` vs system `openrsync protocol version 29`). Full numbers:
[`benchmarks/crsync/results.md`](../../benchmarks/crsync/results.md).

| Workload | crsync | rsync (openrsync) | Bytes on the wire (crsync vs rsync) |
| --- | --- | --- | --- |
| 64 MiB, 64-byte in-place mutation | 4501.7 ms | 885.5 ms (4.1x faster) | **65,652 B** vs 67,117,211 B |
| 64 MiB, 64 KiB inserted at front | 8000.1 ms | 1722.3 ms (4.6x faster) | **131,175 B** vs 67,182,755 B |
| 64 MiB unchanged (no-op rescan) | **8.8 ms** | 40.8 ms (4.6x slower) | 40 B vs 113 B |
| 64 MiB first full sync | 6462.5 ms | 2746.9 ms (2.4x faster) | 67.1 MB vs 67.1 MB |
| 300 small files, fresh sync | **552.0 ms** | 625.4 ms | — |
| 300 small files, no-op rescan | **114.0 ms** | 160.2 ms | — |
| 300 small files, 1 changed | 313.4 ms | 51.7 ms (6.1x faster) | — |

The point of the delta engine shows in the byte counts: a 64-byte edit in a
64 MiB file costs 65.6 KB on the wire (0.1%) instead of the full 67 MB. On
wall-clock crsync is **slower** than openrsync for transfers that actually move
data (the SHA-256 signature pass, block matching and whole-file verification
cost CPU), and **faster** for no-op rescans and fresh many-small-file syncs.
Note that this openrsync build sent the whole file for the delta workloads
(its default path here), so the byte comparison measures crsync's delta engine
rather than an rsync delta.

## Screenshot

![crsync session](../../docs/screenshots/crsync/session.png)

## Compiler notes (C+ 0.3.3-alpha, default safe mode)

- `.hp` helpers are precompiled without the allocator instrumentation the
  `.cp` translation unit gets. Mixing a header-allocated pointer with a
  `.cp` `free()` triggers the runtime's double-free ledger on address reuse.
  `src/crsync_mem.hp` routes every helper allocation through
  `cplus_register_allocation` / `cplus_free_registered`, so all memory is
  tracked in one table.
- The safe runtime checks numeric narrowing: `(uint8_t)x` where `x > 255`
  traps at runtime. Byte-packing code masks explicitly (`x & 0xFF`).
- Stack arrays are tracked up to 1024 elements; larger buffers (`crsync_reader`,
  path scratch buffers) are heap-allocated.
- Build flags match the other CLI apps: `--release --default --no-werror --sanitize=none`.
