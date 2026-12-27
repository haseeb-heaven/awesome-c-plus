# cpm — package manager for C+ projects

`cpm` is a self-contained package manager for C+: a project manifest
(`cplus.json`), semantic-version dependency resolution with transitive
dependencies and backtracking, a lockfile (`cplus.lock`) with SHA-256
integrity hashes, local and HTTP registries, verified installs into a
per-project `vendor/cache/` directory, generated build-integration files, and
`pack` / `publish` for building and registering your own packages. It is a
single Modern C+ binary with no runtime dependencies beyond zlib.

```text
$ cpm init app --name demo-app --registry ../registry
Initialized C+ project demo-app 0.1.0
  created app/cplus.json
  created app/src/main.cp
$ cpm add clog
added clog ^1.2.0
resolved 2 package(s) -> cplus.lock
  cbase                1.4.0
  clog                 1.2.0
installed 2 package(s) into vendor/cache (0 cached); wrote vendor/cpm_deps.h
$ cpm explain
demo-app 0.1.0
  + clog 1.2.0 [^1.2.0]
    + cbase 1.4.0 [^1.0.0]
$ cpm pack
packed demo-app 0.1.0 -> app/dist/demo-app-0.1.0.tar.gz (2 files, 267 bytes)
sha256:958dafc78422cc603c8d8c964031c6c760c671f29d806923c6ad222c819fd0
```

![cpm terminal session: publish, init, add, list, explain, outdated, pack, selftest](../../docs/screenshots/cpm/session.png)

## Why C+

`cpm` is ~3.1k lines of Modern C+ (`.cp` / `.hp`, no `--legacy-c`) with a
hand-written SHA-256, JSON parser, semver matcher, ustar+gzip reader/writer and
HTTP/1.1 socket client. C+ keeps the zero-dependency, direct-syscall feel of C
while the compiler's nullability, bounds and ownership checks keep the pointer
heavy parts (tarball parsing, resolver arrays) from silently corrupting memory.
The release binary is ~175 KB and resolves a 250-package registry in under
10 ms (see benchmarks below).

## Features

- **Manifest** — `cplus.json` with `name`, `version`, `description`, optional
  `registry`, `include`, `libs`, and a `dependencies` map of
  `name → semver range` (or `{ "version": range }`).
- **Semver ranges** — exact, `=`, `^` (with 0.x rules), `~`, `>=`, `>`, `<=`,
  `<`, wildcards (`1.2.x`, `1.x`), `*`/`any`, comma/whitespace AND, `||` OR.
  Prereleases only match ranges that explicitly mention a prerelease.
- **Transitive resolution with backtracking** — picks the highest version
  satisfying every constraint; if a higher version of a package breaks another
  constraint, the resolver backtracks to a lower version. Genuine conflicts fail
  with an explicit `version conflict ... does not satisfy ...` message and exit
  code 3, with the full chain of requesters named.
- **Lockfile** — `cplus.lock` pins every package (name, version, source,
  `sha256:` integrity, direct dependencies) and records the manifest's hash so
  `--frozen` can detect drift.
- **Registries** — a local directory or an `http://` URL containing
  `index.json` plus tarballs. Resolution order for the registry is
  `--registry`, `$CPM_REGISTRY`, then the manifest's `"registry"` field.
- **Verified install** — downloads each locked tarball into
  `vendor/cache/.tarballs/`, checks its SHA-256 against the lockfile, unpacks it
  into `vendor/cache/<name>-<version>/`, verifies the embedded manifest's
  name/version, and writes an install stamp. A hash mismatch removes the
  tarball and exits with code 4.
- **Build integration** — generates `vendor/cpm_deps.h` (per-dependency version
  macros, include path table, library flag table) and `vendor/cpm_flags.txt`
  (`-I` / `-l` lines) so `c+` builds can consume installed packages with
  `c+ src/main.cp -I vendor $(cat vendor/cpm_flags.txt)`.
- **Offline mode** — `cpm install --offline` unpacks only from the cached
  tarballs (verifying hashes again) and never touches the network; cache misses
  exit with code 5.
- **Commands** — `init`, `add`, `remove`, `resolve`/`lock`, `install`, `list`,
  `outdated`, `explain`, `pack`, `publish`, `--selftest`, `--help`,
  `--version`.
- **Packing/publishing** — `pack` produces a deterministic `.tar.gz`
  (manifest + `src/` + `include/` + `README.md` + `LICENSE`) and prints its
  SHA-256; `publish` packs and adds the version to a local registry's index.

## Manifest and lockfile

`cplus.json`:

```json
{
  "name": "demo-app",
  "version": "0.1.0",
  "dependencies": {
    "clog": "^1.2.0",
    "cbase": { "version": ">=1.0.0, <2.0.0" }
  }
}
```

`cplus.lock` (generated; check it in):

```json
{
  "lockfile_version": 1,
  "manifest_hash": "sha256:...",
  "packages": [
    {
      "name": "cbase",
      "version": "1.4.0",
      "source": "tarballs/cbase-1.4.0.tar.gz",
      "integrity": "sha256:...",
      "dependencies": {}
    }
  ]
}
```

Registry `index.json`:

```json
{
  "schema": 1,
  "packages": {
    "clog": {
      "description": "Structured logging for C+",
      "versions": {
        "1.2.0": {
          "tarball": "tarballs/clog-1.2.0.tar.gz",
          "integrity": "sha256:...",
          "dependencies": { "cbase": "^1.0.0" }
        }
      }
    }
  }
}
```

## Build

Requirements: the C+ compiler (`c+` v0.4.0-alpha) and zlib (present on macOS
and Linux; `libz-dev` / `zlib1g-dev` on Debian/Ubuntu), plus Python 3 for the
tests and benchmarks.

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"   # or scripts/bootstrap-toolchain.sh
cd apps/cpm
./build.sh --release        # -> bin/cpm and dist/cpm-macos-arm64
./build.sh --debug          # -> bin/cpm (unoptimised)
```

`build.sh` honors `CPLUS=/path/to/c+` and prints the binary path as its last
line.

**Linux.** Same script: `./build.sh --release` writes
`dist/cpm-linux-x86_64` or `dist/cpm-linux-arm64` depending on the host.

**Windows.** Not supported natively yet: cpm uses POSIX sockets (`netdb.h`,
`sys/socket.h`), `unistd.h`, `dirent.h` and zlib, which the C+ 0.4.0-alpha
Windows backend does not provide out of the box. `build.ps1` explains this and
exits non-zero; use WSL2 with the Linux toolchain (`bash build.sh`).

## Usage

```sh
cpm init myapp                       # create cplus.json + src/main.cp
cpm add clog                         # add ^latest, resolve, lock, install
cpm add clog@^1.2.0 --no-install     # manifest + lock only
cpm resolve                          # resolve + write cplus.lock (alias: lock)
cpm install                          # fetch, verify SHA-256, unpack, generate header
cpm install --offline                # unpack from vendor/cache/.tarballs only
cpm install --frozen                 # fail if cplus.lock is out of date
cpm list                             # locked deps, direct vs transitive, installed
cpm list --json
cpm outdated                         # locked version vs latest in registry
cpm explain                          # dependency tree
cpm explain cbase                    # why cbase@1.4.0 was chosen (all constraints)
cpm remove clog                      # edit manifest, re-resolve, prune vendor
cpm pack                             # dist/<name>-<version>.tar.gz + sha256
cpm publish --registry ../registry   # pack + add to a local registry
cpm --selftest                       # 19 built-in checks (TAP)
```

Global options: `--registry <dir|url>`, `-C <dir>`, `--offline`, `--frozen`,
`--force`, `--no-install`, `--json`, `--name`, `--out`.

### HTTP registry

Start any static HTTP server over a registry directory (for example
`python3 -m http.server 8099 -d registry`) and use
`--registry http://127.0.0.1:8099`. cpm fetches `<base>/index.json` and the
tarballs listed in it, handling `Content-Length`, chunked transfer encoding,
and connection-close bodies. `https://` URLs are rejected by the built-in
socket client.

## Compatibility matrix

cpm borrows the manifest/lockfile/registry model of Cargo, npm and pip but
does not aim to be compatible with them.

| Capability | cpm | Cargo (Rust) | npm | pip |
| --- | --- | --- | --- | --- |
| Project manifest (`cplus.json`) | ✅ | ✅ `Cargo.toml` | ✅ `package.json` | ⚠️ `pyproject.toml` |
| Semver ranges (`^`, `~`, `>=`, wildcards, OR) | ✅ | ✅ | ✅ | ⚠️ PEP 440 ranges |
| Transitive resolution + backtracking | ✅ | ✅ | ✅ | ✅ |
| Lockfile with integrity hashes | ✅ SHA-256 | ✅ | ✅ | ⚠️ hashes |
| Local directory registry | ✅ | ⚠️ path/registry | ⚠️ | ⚠️ |
| HTTP registry | ✅ (`http://`, plain sockets) | ✅ | ✅ | ✅ |
| HTTPS / TLS registry | ❌ | ✅ | ✅ | ✅ |
| Registry publish command | ⚠️ local dir only | ✅ | ✅ | ✅ |
| Git / path dependencies | ❌ | ✅ | ✅ | ✅ |
| Offline install from cache | ✅ | ✅ | ✅ | ✅ |
| Deterministic `pack` + sha256 | ✅ | ✅ | ✅ | ⚠️ |
| Dependency explanation | ✅ `explain` | ✅ `tree` | ✅ `why` | ✅ `show` |
| Checks outdated versions | ✅ | ✅ | ✅ | ✅ |
| Workspaces / monorepos | ❌ | ✅ | ✅ | ❌ |
| Yanked versions, audit, CVE DB | ❌ | ⚠️ advisory DB | ✅ | ✅ |
| Signature verification | ❌ (SHA-256 only) | ⚠️ | ⚠️ | ⚠️ |
| `vendor/` build integration | ✅ header + flags | ✅ | ❌ | ❌ |
| Native `c+ build` integration | ⚠️ generated header/flags only | ✅ | ❌ | ❌ |

## Honest gaps

- **No HTTPS.** The HTTP client is a small plain-socket GET implementation, so
  `https://` registries are rejected with a clear error; use `http://` on a
  trusted network or a local registry.
- **Publishing is local-only.** `publish` writes to a local registry directory;
  there is no authenticated HTTP upload protocol.
- **No path or Git dependencies**, no workspaces, no yanked-version metadata,
  no vulnerability audit and no package signatures — integrity is SHA-256 only,
  and the lockfile is only as trustworthy as the registry index it came from.
- **Tarballs are ustar + gzip** with regular files/directories; pax extended
  headers, symlinks, hardlinks and long GNU `L` names are not extracted (paths
  are split into the ustar prefix field). Absolute and `..` paths are rejected.
- **Resolver** is a complete backtracking search over the registry index, not
  an optimizing SAT/PubGrub solver: it returns the first solution found in
  highest-version-first order, which is deterministic but not guaranteed to
  maximize every package simultaneously.
- **No global cache**; tarballs live per project in `vendor/cache/.tarballs/`
  so offline re-installs work per checkout.
- **Windows** is unsupported natively (POSIX sockets + zlib); WSL2 works.

## Tests

```sh
python3 -m pytest tests/cpm -q     # 36 end-to-end tests
scripts/test-all.sh cpm            # repository runner
apps/cpm/bin/cpm --selftest        # 19 built-in assertions
```

The suite builds the binary if needed, creates local and HTTP registry
fixtures on loopback, and covers init, pack, publish, semver ranges,
transitive diamond resolution, backtracking, version conflicts, rollback of a
failed `add`, install/verify, integrity mismatches, offline cache hits/misses,
frozen lockfiles, list/outdated/explain JSON, remove/prune, and a real compile
+ run of a program that includes the generated `vendor/cpm_deps.h`. See
[tests/cpm/README.md](../../tests/cpm/README.md).

## Benchmark

Measured on this machine (Apple M2, 8 GB, macOS 27.2.1 arm64, C+ 0.4.0-alpha
`--release`) with `python3 benchmarks/cpm/bench.py`:

| Workload | Original — Python reference (s) | C+ cpm (s) | Verdict |
| --- | ---: | ---: | --- |
| Resolve 250-package registry (750 versions, 250 resolved) | 0.0464 | 0.00940 | C+ faster 4.9x |
| Pack 121 files (vs system `tar -czf`) | 0.0682 | 0.0101 | C+ faster 6.7x |

Full table, run spread, method and what each number includes:
[benchmarks/cpm/results.md](../../benchmarks/cpm/results.md).

## Layout

```text
apps/cpm/
  src/cpm.cp            CLI, commands, pack/publish
  src/semver.hp         versions and ranges
  src/resolver.hp       backtracking resolver
  src/model.hp          manifest / lockfile / registry index
  src/registry_io.hp    local + HTTP registry loading
  src/http.hp           HTTP/1.1 GET over plain sockets
  src/tar.hp            ustar + gzip pack/extract
  src/install.hp        verify, unpack, build-integration header
  src/json.hp           JSON DOM parser/serializer
  src/sha256.hp         SHA-256
  src/selftest.hp       --selftest
```
