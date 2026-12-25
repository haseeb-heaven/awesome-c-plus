# cpip — an offline, pip-compatible wheel installer in C+

`cpip` is a single-binary subset of pip for **local wheelhouse installs** (zero
network): `install`, `download`, `wheel`, `uninstall`, `freeze`, `list`, `show`,
`check`, `hash`, `cache` and `verify`. It reads real Python wheels (`.whl` =
zip with `<dist>-<ver>.dist-info/METADATA` and `RECORD`), verifies every SHA-256
recorded in `RECORD`, extracts files into the target, writes pip-style
`RECORD`/`INSTALLER`/`*.dist-info` directories and keeps an unpacked-wheel cache
so repeat installs skip inflation and verification.

Its CLI mirrors [`tryalan-ai/bpip`](https://github.com/tryalan-ai/bpip) (a
drop-in pip rewrite in Blood) and pip 26.x: same command verbs, option names,
output shapes and exit codes where an offline wheelhouse allows it. The gap
versus bpip is documented in [Fidelity mapping](#fidelity-mapping): there is no
HTTP index, no sdist build, no resolver backtracking across indexes, and no
VCS/PEP 517 build isolation.

![cpip session](../../docs/screenshots/cpip/session.png)

Everything is implemented in C+ with no third-party libraries: the ZIP reader,
a DEFLATE inflater (stored, fixed and dynamic Huffman blocks), SHA-256,
SHA-384/SHA-512, base64 (urlsafe, unpadded), PEP 440 versions/specifiers,
PEP 508 requirement + marker parsing, a small JSON parser/writer for the
manifest, and a minimal RECORD CSV parser (including quoted paths).

## Why C+

The hot paths are byte-in/byte-out loops (inflate, SHA-256) over small structs,
and the tool is meant to be a single portable executable. C+ keeps that control
while the manifest's JSON tree and growable buffers become small RAII classes
with `drop()` cleanup and the safety mode checks indexes and allocation extents.

## Modern C+

`cpip` is Modern C+ only: the source compiles in the compiler's default mode
(no `--legacy-c`) and uses the C+ stdlib for all allocation and ownership.

- **`Buf`** — growable byte buffer built on the arena allocator from
  `stdlib/arena.hp` (`stdlib_datastack` with a VM reservation): growth is a
  bump, `drop()` unmaps the region. It carries the wheel image, extracted files,
  RECORD text and the manifest writer.
- **`Zip`** — class owning the wheel bytes (`Buf`) and the central directory
  as `vector<ZipEntry, arena>` (`stdlib/ctl/vector.hp`); `drop()` releases both.
- **`JDoc`** — class wrapping a `stdlib_arena`; every manifest JSON node, key,
  string and child array is bump-allocated from it and freed with one `drop()`.
- **`StageArena`** — one arena per install holds the verified file payloads;
  the staged list is a `vector<StagedFile, arena>` and RECORD rows are a
  `vector<RecordRow, arena>`.
- The pipe-style helpers (`copy_file_bytes`, hash/cache I/O) use fixed stack
  buffers and syscalls, so the warm cache copy path does not allocate per file.
- No `malloc`, `calloc`, `realloc` or `free` calls remain in `src/cpip.cp`.

## Build

```sh
./build.sh    # macOS / Linux → bin/cpip and dist/cpip-macos-arm64
powershell -File build.ps1   # Windows (see note in build.ps1; not executed here)
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+`.

## Usage

```sh
cpip [global options] <command> [options]

cpip install <wheel-file|name|requirement>...
    [--wheelhouse DIR] [-f|--find-links DIR]... [-r|--requirement FILE]
    [--no-deps] [--force-reinstall] [-U|--upgrade]
    [-t|--target DIR] [--prefix DIR] [--python VENV]
    [--no-compile] [--dry-run] [--no-cache-dir] [--cache-dir DIR] [-q]
cpip download <wheel-file|name>... [-d|--dest DIR] [-f DIR] [-r FILE] [--no-deps]
cpip wheel <wheel-file|name>... [-w|--wheel-dir DIR] [-f DIR] [-r FILE] [--no-deps]
cpip uninstall [-y|--yes] [-r FILE] <name>...
cpip freeze [--all] [--path DIR] [--exclude NAME]
cpip list [--format columns|freeze|json] [--path DIR] [--exclude NAME]
cpip show [-f|--files] <name>...
cpip check
cpip hash [-a sha256|sha384|sha512] <file>...
cpip cache [--format human|abspath] <dir|info|list|remove|purge>
cpip verify
cpip --version | --help
```

Global options: `--python VENV` (install/inspect a virtual environment),
`--cache-dir DIR`, `--no-cache-dir`, `-q/--quiet`, `-v/--verbose`,
`--no-input`, `--no-color`, `-V/--version`.

Defaults: `--wheelhouse $CPIP_WHEELHOUSE` or `./wheelhouse`; `--target
$CPIP_TARGET` or `./.cpip`; cache `$CPIP_CACHE_DIR` or `~/.cache/cpip`.

### install

- `install <name>` scans `--wheelhouse` plus every `--find-links` directory for
  `<name>-<version>-*.whl` (PEP 503 normalized, case-insensitive), picks the
  highest version satisfying any requirement specifier (`==`, `!=`, `<=`, `>=`,
  `<`, `>`, `~=`, wildcards), and installs it. `install path/to/file.whl`
  installs that file directly.
- `-r requirements.txt` reads pinned requirements (comments, blank lines,
  nested `-r`, `pkg>=1.0` specifiers; option lines are accepted/ignored).
- `Requires-Dist` dependencies are installed recursively from the same local
  wheelhouse (with version specifiers honoured); `; extra == "..."` markers are
  skipped, platform/python markers are evaluated. `--no-deps` disables that.
- Every file listed with a `sha256=` hash in `RECORD` is inflated in memory and
  verified **before** anything is written to the target. A mismatch aborts with
  exit code 1 and leaves the target untouched. Unsafe paths (absolute, drive
  letters, `..` components) are rejected.
- Installs write the wheel files, a pip-style `RECORD` (hashes for every file,
  unhashed RECORD row) and `<dist>.dist-info/INSTALLER` (`cpip`).
- `--python VENV` reads `VENV/pyvenv.cfg` (`version = 3.12.1`), resolves
  `<venv>/lib/pythonX.Y/site-packages` (or `Lib/site-packages`) and installs
  there without a `cpip-manifest.json`. `--prefix DIR` uses
  `<DIR>/lib/pythonX.Y/site-packages` with the detected/default Python version.
- `--target DIR` installs into `DIR` and keeps `cpip-manifest.json`; installing
  the same version again prints `Requirement already satisfied: ...` and exits
  immediately unless `--force-reinstall` is given. `--no-compile` is accepted
  (no bytecode is ever compiled). `--dry-run` resolves and prints `Would install`.
- `--prefix`/`--python` installs rely on the regular `*.dist-info` directories,
  so `list`/`freeze`/`show`/`check`/`uninstall` work on any Python environment
  with dist-info metadata.

### list / freeze / show / check

- `list` defaults to pip's two-column `Package` / `Version` table with a dash
  separator; `--format freeze` prints `name==version`; `--format json` prints
  pip's `[{"name": ..., "version": ...}]`.
- `freeze` prints installed packages sorted by name as `name==version`
  (excluding `pip` unless `--all`).
- `show` prints `Name`, `Version`, `Summary`, `Home-page`, `Author`,
  `Author-email`, `License`, `Location`, `Requires`, `Required-by`; multiple
  packages are separated by `---`; `-f/--files` lists `RECORD` rows.
- `check` evaluates each `Requires-Dist` against installed packages and prints
  pip's missing/incompatible messages; exit 1 when broken, 0 with
  `No broken requirements found.` otherwise.

### uninstall

`uninstall -y <name>` finds the package's `*.dist-info/RECORD`, removes every
listed file (pruning now-empty directories), deletes the dist-info directory and
cleans the `cpip-manifest.json` entry when present. It prints pip's
`Found existing installation` / `Uninstalling` / `Successfully uninstalled`
lines. Without `-y` it prompts `Proceed (Y/n)?`.

### download / wheel / hash

- `download` resolves requirements, validates each wheel is a real zip with
  `METADATA`/`RECORD`, copies it to `-d/--dest` and prints `Saved <path>` and
  `Successfully downloaded ...`; dependencies are copied too unless `--no-deps`.
- `wheel` validates/copies matching wheels from the wheelhouse to
  `-w/--wheel-dir` (or `.`), printing `Created wheel for ...` /
  `Stored in directory:` / `Saved ...` / `Successfully built ...`.
- `hash` computes SHA-256 (default), SHA-384 or SHA-512 and prints pip's
  `<path>:\n--hash=<alg>:<hex>`.

### cache (unpacked-wheel cache)

Every cold install also writes the verified file image to
`<cache>/unpacked/<key>/` (`files/` + `meta.txt`, key = SHA-256 of wheel
basename+size+mtime). A later install of the same wheel:

1. if the same version is already in the target, skips unpacking entirely
   (`Requirement already satisfied`, ~5 ms);
2. otherwise copies the unpacked image from the cache into the target without
   inflating or re-verifying the wheel.

`cpip cache dir` prints the cache directory; `cache info` prints pip-style
location/size fields plus unpacked-cache fields; `cache list [pattern]` lists
cached wheels (`--format abspath` prints entry directories); `cache remove
<pattern>` and `cache purge` delete entries and print `Files removed: N`.

### verify

`verify` re-hashes files in the target against `cpip-manifest.json` (the
manifest-backed extra kept for the `.cpip` default target).

### Example session

```console
$ cpip install cplus-cli --wheelhouse ./wheelhouse --target ./env
Looking in wheelhouse: ./wheelhouse
Collecting cplus-cli
Installed cplus-cli-1.2.0 (6 files, 634 bytes) into ./env
$ cpip list --target ./env
Package    Version
---------- -------
cplus-cli  1.2.0
cplus-web  0.4.2
$ cpip show cplus-cli --target ./env
Name: cplus-cli
Version: 1.2.0
...
$ cpip check --target ./env
No broken requirements found.
$ cpip hash ./wheelhouse/cplus_cli-1.2.0-py3-none-any.whl
./wheelhouse/cplus_cli-1.2.0-py3-none-any.whl:
--hash=sha256:...
$ cpip uninstall -y cplus-cli --target ./env
Found existing installation: cplus-cli 1.2.0
Uninstalling cplus-cli-1.2.0:
  Successfully uninstalled cplus-cli-1.2.0
```

## Tests

```sh
python3 -m unittest tests/cpip/test_cpip.py -v
# or: bash scripts/test-all.sh cpip
```

29 end-to-end tests that generate real wheels and assert installs (name, wheel
path, `-r`, `--find-links`, deps/`--no-deps`, `--force-reinstall`, `--prefix`,
`--python` venv, `--no-compile`), hash-verification failures, traversal
rejection, manifest contents, `list` columns/freeze/json, `freeze`, `show`
(fields/files/Required-by), `check` (missing + all PEP 440 specifier kinds),
`uninstall` via RECORD, `download`, `wheel`, `hash` (sha256/sha384/sha512),
`cache` info/list/purge and warm-cache/no-cache installs. Details in
`tests/cpip/README.md`.

## Benchmark

`python3 benchmarks/cpip/bench.py --write` compares `cpip install` cold
(`--no-cache-dir`), warm cache hit (new target), and already-installed no-op
against `benchmarks/cpip/baseline_install.py`, the same algorithm in Python
using `zipfile` + `hashlib` + `json`.

| Wheel | Scenario | cpip (C+) | Python baseline | Ratio (py/cpip) |
| --- | --- | ---: | ---: | ---: |
| `benchpkg` (304 files, 3.74 MB) | fresh install, no cache | 183.8 ms | 142.6 ms | 0.78x |
| `benchpkg` | warm cache hit | 60.1 ms | 82.5 ms | 1.37x |
| `benchpkg` | already installed (no-op) | 4.6 ms | 82.5 ms | 18.13x |
| `manyfiles` (2003 files, 0.22 MB) | fresh install, no cache | 350.0 ms | 342.3 ms | 0.98x |
| `manyfiles` | warm cache hit | 357.0 ms | 285.9 ms | 0.80x |
| `manyfiles` | already installed (no-op) | 5.6 ms | 285.9 ms | 51.35x |

A ratio above 1.0x means `cpip` was faster. Best of N runs (the host was shared
with other builds, so absolute times drift). Honest summary: cold installs are
slower than the Python baseline on the large mixed wheel because its DEFLATE and
SHA-256 come from native zlib/OpenSSL, while `cpip` uses its own portable C
implementations; on many tiny files the two are at parity. The warm cache path
is the headline: it skips inflation and SHA-256 verification entirely — an
already-installed wheel completes in ~5 ms, and copying a warm `benchpkg` image
to a new target takes ~60 ms vs ~83 ms for the Python baseline. These numbers
are from the arena-backed Modern C+ build.

Full method, wheel shapes and raw numbers: `benchmarks/cpip/results.md`.

## Fidelity mapping

The reference is `tryalan-ai/bpip` (`cli.blood`, `commands_install.blood`,
`commands_inspect.blood`, `commands_util.blood`, `commands_uninstall.blood`,
`requirements.blood`, `pep440.blood`, `pep508.blood`, `metadata.blood`,
`env.blood`, `wheel.blood`), which targets byte-for-byte pip 26.x CLI parity.
Offline cpip implements the local subset:

| bpip / pip feature | cpip implementation | Status |
| --- | --- | --- |
| Global `--python VENV`, `-q`, `--cache-dir`, `--no-cache-dir`, `--no-color`, `-V/--version` | `main` global parser + `venv_site_packages()` reading `pyvenv.cfg` | Covered (venv site-packages/POSIX layout; Windows layout best-effort) |
| `install` wheel file, name from index/`--find-links`, `-r`, `--no-deps`, `--target`, `--prefix`, `--force-reinstall`, `--ignore-installed`, `--upgrade`, `--no-compile`, `--dry-run` | `cmd_install`, `install_requirement_text`, `install_one_wheel`, `read_requirements_file` | Covered for local wheelhouses |
| Wheel selection by PEP 503 name + PEP 440 specifier (`==`, `!=`, `<=`, `>=`, `<`, `>`, `~=`, wildcards), epochs/pre/post/dev/local ordering | `pep440_parse`, `pep440_cmp`, `pep440_spec_match`, `scan_dir_best` | Covered |
| `Requires-Dist` dependency resolution, extras/`extra ==` skipping, environment markers | `req_parse`, `marker_eval`, recursive install in `install_one_wheel` | Covered for local wheels (no cross-index backtracking) |
| `RECORD` verification, `INSTALLER`, pip-style `RECORD` rewrite, dist-info metadata | `install_wheel`, `meta_header_get/collect` | Covered |
| Unpacked wheel cache / warm install fast path (`cache list/info/purge/remove`, APFS clonefile in bpip) | `#cache` section, `cache_key_for_wheel`, `warm_install_from_cache` (file-copy cache, not APFS clonefile) | Covered; warm cache hit skips inflation/verification (~5 ms no-op) |
| `list` (`--format columns/freeze/json`, `--path`, `--exclude`) | `cmd_list` | Covered; optional `--outdated`/`--uptodate` need network and are not supported |
| `freeze` (`--all`, `--path`, `--exclude`; `-r` template mode) | `cmd_freeze` | Basic freeze covered; `-r` template preservation not implemented |
| `show` (all pip fields, multi-package `---`, `-f/--files`) | `cmd_show` | Covered (`Requires`, `Required-by`, `Files`) |
| `check` (missing + incompatible, PEP 440 specs, markers) | `cmd_check` | Covered |
| `uninstall` (`-y`, `-r`, `RECORD` removal, directory pruning, manifest cleanup) | `cmd_uninstall` | Covered; editable/`.egg-info`/console-script launchers not generated |
| `download` (`-d`, `-r`, dependencies, validation) | `cmd_download_or_wheel(is_wheel=0)` | Covered for wheels; no HTTP download |
| `wheel` (`-w`, validation, copy/build from wheelhouse) | `cmd_download_or_wheel(is_wheel=1)` | Covered; no sdist/PEP 517 wheel build |
| `hash` (`-a sha256/sha384/sha512`) | `cmd_hash` + scalar SHA-256/384/512 | Covered |
| `cache dir/info/list/remove/purge` (`--format human/abspath`) | `cmd_cache` | Covered for the unpacked-wheel cache; no HTTP cache directories |
| `verify` (manifest re-hash) | `cmd_verify` | cpip extra not present in bpip |
| `--version` | Prints `cpip 0.2.0` | Covered (not pip's "pip X from ..." banner) |
| HTTP index / PEP 691 JSON / PEP 503 HTML, `--index-url`, `--extra-index-url` | — | **Gap:** zero network by design; flags accepted and ignored |
| sdist `.tar.gz`/`.zip`/local dir + PEP 517/660 builds, editable installs (`-e`) | — | **Gap:** wheels only |
| Entry-point console/gui script generation, `.data/` scheme mapping, shebang rewriting, bytecode compile | — | **Gap:** wheel `.data` files are extracted literally; `--no-compile` is a no-op |
| VCS requirements, `pylock.toml` (`lock`), `inspect`, `debug`, `index`, `config`, `search`, `completion` | — | **Gap:** commands not implemented (also no `pip.conf` reader) |
| PEP 668 externally-managed-environment refusal, `--user` scheme, cross-platform `--platform`/`--abi` | Accepted/ignored flags where possible | **Gap:** no host environment probing beyond `pyvenv.cfg` |
| Byte-for-byte pip 26 output parity | Same message shapes for list/freeze/show/check/uninstall/hash/cache | Partial: install progress lines are simpler than pip's (`Looking in wheelhouse` vs `Collecting`/`Processing`) |

## Screenshot

`docs/screenshots/cpip/session.png` — an actual terminal session (install,
list, verify, uninstall) rendered to PNG.

## Layout

```
apps/cpip/
  src/cpip.cp       ZIP reader, inflate, SHA-256/384/512, base64, PEP 440/508,
                    JSON manifest, dist-info scan, cache, CLI
  build.sh, build.ps1
  README.md
tests/cpip/test_cpip.py
benchmarks/cpip/bench.py, baseline_install.py, results.md
docs/screenshots/cpip/session.png
dist/cpip-macos-arm64
```
