# cpip — an offline, pip-like wheel installer in C+

`cpip` is a single-binary subset of pip for **local wheelhouse installs** (no
network): it resolves a wheel by name from a directory, reads the wheel's
`METADATA` and `RECORD` from the zip, verifies every SHA-256 hash recorded in
`RECORD`, extracts the files into a target directory, and maintains a JSON
installed manifest. `list`, `uninstall` and `verify` work against that manifest.

![cpip session](../../docs/screenshots/cpip/session.png)

Everything is implemented in C+ with no third-party libraries: the ZIP reader,
a DEFLATE inflater (stored, fixed and dynamic Huffman blocks), SHA-256,
base64 (urlsafe, unpadded), a small JSON parser/writer for the manifest, and a
minimal RECORD CSV parser (including quoted paths).

## Why C+

The hot paths are byte-in/byte-out loops (inflate, SHA-256) over small structs,
and the tool is meant to be a single portable executable. C+ keeps that control
while the manifest's JSON tree and growable buffers become small RAII classes
with `drop()` cleanup and the safety mode checks indexes and allocation extents.

## Build

```sh
./build.sh    # macOS / Linux → bin/cpip and dist/cpip/cpip-macos-arm64
powershell -File build.ps1   # Windows (see note in build.ps1; not executed here)
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+`.

## Usage

```sh
cpip install <wheel-file-or-name> [--wheelhouse DIR] [--target DIR] [--force] [--quiet]
cpip list [--target DIR] [--json]
cpip uninstall <name> [--target DIR]
cpip verify [--target DIR]
cpip --version | --help
```

Defaults: `--wheelhouse $CPIP_WHEELHOUSE` or `./wheelhouse`; `--target
$CPIP_TARGET` or `./.cpip`.

- `install <name>` scans the wheelhouse for `<name>-<version>-*.whl`
  (`-`/`_` normalized, case-insensitive) and picks the highest version by
  numeric component comparison. `install path/to/file.whl` installs that file.
- Every file listed with a `sha256=` hash in `RECORD` is inflated in memory and
  verified **before** anything is written to the target. A mismatch aborts with
  exit code 1 and leaves the target untouched. Unsafe paths (absolute, drive
  letters, `..` components) are rejected.
- `cpip-manifest.json` in the target records each installed package's name,
  version, wheel, file list and per-file SHA-256 (hex).
- `verify` re-hashes installed files against the manifest.
- `uninstall` deletes the package's files, prunes now-empty directories and
  updates the manifest.

Example session:

```console
$ cpip install cplus-cli --wheelhouse ./wheelhouse --target ./env
Looking in wheelhouse: ./wheelhouse
Installed cplus-cli-1.2.0 (6 files, 634 bytes) into ./env
$ cpip list --target ./env
Package              Version      Files    Wheel
cplus-cli            1.2.0        6        cplus_cli
cplus-web            0.4.2        6        cplus_web
$ cpip verify --target ./env
OK cplus-cli (6 files)
OK cplus-web (6 files)
Verified 12 files across 2 package(s)
$ cpip uninstall cplus-cli --target ./env
Uninstalled cplus-cli-1.2.0 (6 files removed)
```

## Run in the browser (WebAssembly)

Built to `web/wasm/cpip.wasm` by `web/build-wasm.sh` from this same source
(`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`, which
also implements the directory/stat calls over its in-memory file system).

Try it in `web/index.html`: `cpip --help`, `cpip list --target /site`,
`cpip verify --target /site` (installing a wheel needs a wheel file).

## Tests

```sh
python3 -m unittest tests/cpip/test_cpip.py -v
```

13 end-to-end tests that generate real wheels and assert on installs, hash
verification failures, path-traversal rejection, manifest contents, listing,
uninstall/pruning, tamper detection and env-var defaults. Details in
`tests/cpip/README.md`.

## Benchmark

`python3 benchmarks/cpip/bench.py --write` compares `cpip install` (fresh and
cached reinstall) with `benchmarks/cpip/baseline_install.py`, the same
algorithm in Python using `zipfile` + `hashlib` + `json`.

| Wheel | Scenario | cpip (C+) | Python baseline | Ratio (py/cpip) |
| --- | --- | ---: | ---: | ---: |
| `benchpkg` (304 files, 3.74 MB) | fresh install | 171.0 ms | 92.5 ms | 0.54x |
| `benchpkg` | cached reinstall | 195.2 ms | 97.6 ms | 0.50x |
| `manyfiles` (2003 files, 0.22 MB) | fresh install | 322.5 ms | 382.1 ms | 1.18x |
| `manyfiles` | cached reinstall | 260.9 ms | 274.1 ms | 1.05x |

A ratio above 1.0x means `cpip` was faster. Best of 11 runs (the host was shared with
other builds, so absolute times drift). Honest summary: on the large mixed wheel the
Python baseline wins because its DEFLATE and SHA-256 come from native zlib/OpenSSL,
while `cpip` uses its own portable C implementations; on many tiny files the two are at
parity. Both verify every hash and produce equivalent installed trees.

Full method, wheel shapes and raw numbers: `benchmarks/cpip/results.md`.

## Screenshot

`docs/screenshots/cpip/session.png` — an actual terminal session (install,
list, verify, uninstall) rendered to PNG.

## Layout

```
cli-devtools/cpip/
  src/cpip.cp       ZIP reader, inflate, SHA-256, base64, JSON manifest, CLI
  build.sh, build.ps1
  README.md
tests/cpip/test_cpip.py
benchmarks/cpip/bench.py, baseline_install.py, results.md
docs/screenshots/cpip/session.png
dist/cpip/cpip-macos-arm64
```
