# Building the showcase

Everything here is built with the **C+** compiler (`c+`, release
v0.4.0-alpha). C+ is a C-compatible language with compiler- and runtime-assisted
safety checks for supported patterns — an experimental alpha that is **not
memory-safe in every situation** (see the compiler's
[LIMITATIONS.md](https://github.com/haseeb-heaven/c-plus/blob/main/docs/LIMITATIONS.md)
and [SAFETY_GUARANTEES.md](SAFETY_GUARANTEES.md)). `.cp` sources keep the C ABI
and standard headers, and may use C+ safety features where they help.

## 1. Get the compiler

### macOS / Linux

```sh
scripts/bootstrap-toolchain.sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
```

The script detects the host OS and CPU architecture, downloads the matching
`cplus-v0.4.0-alpha-<platform>-<arch>.tar.gz` asset from
[haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus/releases),
extracts it into `~/.capy/work/cplus-sdk-0.4.0` (override with `CPLUS_SDK_DIR`),
and prints the `PATH` line. It is idempotent — re-running it when the version
is already installed does nothing.

| Host | Release asset |
| --- | --- |
| macOS arm64 | `cplus-v0.4.0-alpha-macos-arm64.tar.gz` |
| macOS x86_64 | `cplus-v0.4.0-alpha-macos-x86_64.tar.gz` |
| Linux x86_64 | `cplus-v0.4.0-alpha-linux-x86_64.tar.gz` |
| Linux arm64 | `cplus-v0.4.0-alpha-linux-arm64.tar.gz` |
| Windows x86_64 / arm64 | `cplus-v0.4.0-alpha-windows-{x86_64,arm64}.zip` (published, untested here) |


Manual install (same thing the script does):

```sh
gh release download v0.4.0-alpha -R haseeb-heaven/c-plus \
  -p 'cplus-v0.4.0-alpha-macos-arm64.tar.gz' -O /tmp/cplus.tar.gz
mkdir -p ~/.capy/work/cplus-sdk-0.4.0
tar xzf /tmp/cplus.tar.gz -C ~/.capy/work/cplus-sdk-0.4.0
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
c+ --version   # C+ 0.4.0-alpha
```

The driver is the 0.4.0 gcc-convention CLI: `c+ src/main.cp --release -o bin/app`.
The old `c+ build ...` subcommand form was removed in 0.4.0 — see
[MIGRATION_0.4.0.md](MIGRATION_0.4.0.md).

No release asset for your host? Build the compiler from source:
<https://github.com/haseeb-heaven/c-plus> (the driver uses the host
Clang/LLVM), then point `CPLUS=/path/to/c+` at it.

### Windows

The v0.4.0-alpha release publishes `cplus-v0.4.0-alpha-windows-x86_64.zip` and
`cplus-v0.4.0-alpha-windows-arm64.zip` (the 0.3.3-alpha release had no Windows
compiler). The showcase's GitHub-hosted CI still runs only on macOS and Linux,
so the Windows packages and the per-project `build.ps1` scripts are untested
here. Extract the zip, add its `bin\` to `PATH` (or set `$env:CPLUS`), or use
WSL2 with the Linux toolchain.

Each project ships a `build.ps1` for the day `c+.exe` is available. As of the
current tree: 39 are functional scripts that invoke the compiler (never executed
in CI because no Windows compiler exists), 4 print a build recipe and exit 0
without building, 28 document that the project is unsupported on native Windows
and exit non-zero, and 4 games have no `build.ps1`. No Windows
binaries are attached to GitHub Releases; the `windows-x86_64` job in
`.github/workflows/release.yml` is disabled and explains what enabling it takes.
The generated [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md) lists the
exact status per project.

Tools needed on any platform: `bash`, `clang` (macOS ships it; Linux
`apt install clang` / `dnf install clang`), `python3` (3.10+), and optionally
`pytest`:

```sh
python3 -m pip install --user pytest
```

## Running downloaded release binaries (macOS)

GitHub strips the executable bit on download, so raw binaries arrive as
`-rw-r--r--`. Run them with:

```sh
chmod +x ./name-macos-arm64 && ./name-macos-arm64
```

Most release builds pass `--release --sanitize=none` to `c+`: the compiler's
release-mode runtime checks stay enabled, and the dynamic UBSan dylib is dropped
so the binary runs without a matching Clang runtime. 48 of the 72 committed
macOS binaries then link only system libraries; 24 link Homebrew libraries —
SDL3 for 20 windowed apps and games (`brew install sdl3`), `openssl@4` for
`ccurl`, `cnginx` and `cssh` (`brew install openssl@4`), `curl` for `cpostman`
(`brew install curl`), and the UBSan dylib for `cmemcached` and `tic-tac-toe`
(their build scripts omit `--sanitize=none`; `brew install llvm`). The exact
per-project list and non-system dylibs are in
[PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md). The `dist/` binaries
and the GitHub release assets are built in separate runs and are not guaranteed
to be byte-identical.

## 2. Build one project

```sh
cd <group>/<project>
./build.sh --release        # or --debug; release is the default
./bin/<project>
```

`build.sh` resolves the compiler from `$CPLUS` or `c+` on `PATH` (12 of 75
scripts define a `CPLUS="${CPLUS:-c+}"` default; export `CPLUS` or put `c+` on
`PATH` for the rest). Most honor `--debug`/`--release` (release is the
default), though 38 of 75 scripts always build in release mode.
The generated matrix records the flags each script actually passes:

```sh
CPLUS=/path/to/c+ ./build.sh --release
```

On Windows (PowerShell), when the project supports it:

```powershell
cd <group>\<project>
.\build.ps1 -Release
.\bin\<project>.exe
```

## 3. Build everything

```sh
scripts/build-all.sh                 # release build of every project
scripts/build-all.sh --debug         # debug builds
scripts/build-all.sh uq mu   # only named projects
```

The script runs every `<group>/<project>/build.sh` under `apps/` and `games/`, continues past
failures, writes per-project logs to `build/logs/<project>-build.log`, and
prints an ok/failed summary table. It exits non-zero if any project failed.
It finds `c+` on `PATH`, via `$CPLUS`, or at `~/.capy/work/cplus-sdk-0.4.0/bin/c+`.

## 4. Run the tests

```sh
scripts/test-all.sh                  # every tests/<project>/
scripts/test-all.sh cpython    # only named projects
```

Each project's suite is plain Python: `tests/<project>/test_*.py`. The root
script uses pytest when installed and falls back to `unittest` discovery.
Run one suite directly with either:

```sh
python3 -m pytest tests/<project> -q
# or, without pytest:
python3 -m unittest discover -s tests/<project> -t tests/<project> -p 'test_*.py'
```

Tests are end-to-end and never touch the network; they build the binary if it
is missing and exercise the real executable. On macOS/Linux make sure `c+` is
on `PATH` (or exported as `CPLUS`) before running them.

## 5. Run the benchmarks

```sh
scripts/bench-all.sh
scripts/bench-all.sh stillroom-backend
# or a single benchmark:
python3 benchmarks/<project>/bench.py
```

Each `benchmarks/<project>/bench.py` prints the numbers it measured on the
current machine; the recorded results live in `benchmarks/<project>/results.md`.

## 6. Release binaries

72 of the 75 projects commit a release build to
`<group>/<project>/dist/<project>-macos-arm64` (the exceptions are the
browser-only WASM games `maze-3d`, `retro-maze-3d` and `snake`). They are built
with `--release` and can be run directly:

```sh
./games/last-drop/dist/last-drop-macos-arm64
```

### GitHub Release assets

The [Releases](https://github.com/haseeb-heaven/awesome-c-plus/releases) page
carries one `.tar.gz` archive per project and platform, named the same way as
`dist/` (the archive holds a single executable with that name):

| Asset | Built on | Runs on |
| --- | --- | --- |
| `<project>-macos-arm64.tar.gz` | `macos-latest` (arm64 runner) | macOS 13+, Apple Silicon |
| `<project>-linux-x86_64.tar.gz` | `ubuntu-latest` | Linux x86_64 with glibc (CLI tools, servers, TUI tools and the games' headless cores) |
| `SHA256SUMS.txt`, `SHA256SUMS-macos-arm64.txt`, `SHA256SUMS-linux-x86_64.txt` | — | `sha256sum -c` / `shasum -a 256 -c` to verify the downloads |

A raw binary attached to a GitHub Release always downloads with mode `0644`
(no executable bit), so the archives are the primary download: `tar` restores
the mode stored in the archive. `chmod +x` is still shown in the snippet as a
fallback for raw binaries and for files copied from another filesystem.

Download and run one:

```sh
gh release download v2.0.0 -R haseeb-heaven/awesome-c-plus -p 'uq-linux-x86_64.tar.gz'
tar -xzf uq-linux-x86_64.tar.gz
chmod +x uq-linux-x86_64
./uq-linux-x86_64 --help
```

On macOS also clear the quarantine flag if Gatekeeper blocks it:
`xattr -d com.apple.quarantine <binary>`.

- **macOS**: the binaries are ad-hoc/locally built (not notarised). If
  Gatekeeper blocks a download, clear the quarantine bit:
  `xattr -d com.apple.quarantine <binary>`. Desktop apps and the games open
  their native window; CLI tools run in Terminal.
- **Linux**: the binaries are ELF x86_64. Seven macOS-only apps are excluded
  from the Linux release matrix (`cbrowser`, `cobs`, `cody`,
  `macos-computer-use`, `macos-launcher`, `sewing-pattern`, `theos-reader`).
  Every other
  `build.sh` is source-portable or needs Linux development packages: SDL3 (`libsdl3-dev`) for the windowed apps and games,
  OpenSSL/zlib or pkg-config for `ccurl`, `cnginx`, `cssh`, `cwget`, and
  Homebrew library paths that are hard-coded in several scripts (see
  `PLATFORM_SUPPORT_MATRIX.md`). Source-level portability is not verified
  release output: the release workflow still skips projects that do not build
  on Linux, and no Linux binary is exercised by the default `test-all` run on
  this Mac. The games build a no-op window stub (`src/mac_window_stub.c`) and
  are driven headlessly with `--selftest`, `--bench`, or CLI flags.
- **Windows**: no `-windows-x86_64.exe` assets are published. See
  [Windows](#windows) above — the C+ v0.4.0-alpha release has no Windows
  compiler binary, so the toolchain would first have to be built from source
  with MSVC/CMake (which the C+ repository's own CI does for
  `windows-x86_64`); several projects' GUIs are also AppKit-only, and some
  `build.ps1` scripts can only build a headless core. The `windows-x86_64`
  job in `release.yml` is left disabled with the full explanation and the
  steps to enable it.

### Release pipeline

`.github/workflows/release.yml` builds the assets:

- **Triggers**: pushing a tag matching `v*`, or `workflow_dispatch` with a
  `tag` input (default `v2.0.0`; the release for that tag must already exist).
  The workflow file has to be on the default branch for `workflow_dispatch`.
  By default the build checks out the release tag's commit; pass
  `source_ref=develop` on dispatch to build from `develop` instead, which
  picks up portability fixes merged after the tag was cut (assets still
  attach to the `tag` release).
- **Jobs**: `linux-x86_64` (`ubuntu-latest`) and `macos-arm64` (`macos-latest`,
  pinned by a `uname -m` check). Each job checks out the tag, runs
  `scripts/bootstrap-toolchain.sh`, exports `CPLUS` / `CPLUS_BIN`, runs every
  `<group>/<project>/build.sh --release`, copies the produced binary to
  `staging/<project>-<os>-<arch>`, checks the file magic (ELF vs Mach-O), runs
  `scripts/package-release.sh <os>-<arch>` to wrap each binary in
  `archives/<project>-<os>-<arch>.tar.gz` (preserving the executable bit) and
  write `SHA256SUMS-<os>-<arch>.txt`, uploads `staging/`, `archives/` and the
  checksum file with `actions/upload-artifact`, and then attaches the archives
  with `gh release upload <tag> ... --clobber`. A `combined-checksums` job
  then merges both platform checksum files into `SHA256SUMS.txt`.
- Each job fails if any project expected by `scripts/release-matrix.json` is
  missing from the built set; macOS-only exclusions are listed there with a
  reason.
- `permissions: contents: write` with `GH_TOKEN: secrets.GITHUB_TOKEN` is
  enough; no extra secrets are needed.

To publish a new version:

```sh
gh release create v1.0.1 --title "C+ Showcase v1.0.1" --notes "..."
gh workflow run release.yml -f tag=v1.0.1
gh run watch

# re-attach binaries to an existing tag from the latest develop sources:
gh workflow run release.yml -f tag=v1.0.0 -f source_ref=develop
```

## CI

`.github/workflows/ci.yml` runs on `macos-latest` and `ubuntu-latest` for
pushes and pull requests to `develop`: it bootstraps the toolchain with
`scripts/bootstrap-toolchain.sh`, checks the scripts, then runs
`scripts/build-all.sh` and `scripts/test-all.sh`. Current failure semantics:

- **Blocking:** the scaffold check, the showcase site tests
  (`node tests/showcase/test_showcase.mjs`, WASM tests), the release-matrix and
  packaging tests, and the full `scripts/build-all.sh` / `scripts/test-all.sh`
  run on both macOS and Linux; logs are uploaded as artifacts.
- There is no Windows job, and the README-vs-release link check runs as an
  advisory step. After changing release assets or build scripts, re-derive the
  generated tables from the release:
  `gh release view v2.0.0 -R haseeb-heaven/awesome-c-plus --json assets --jq '.assets[].name'`
  for the README release table, and `otool -L <dist binary>` plus the build
  scripts for `docs/PLATFORM_SUPPORT_MATRIX.md`.

Generated docs (do not hand-edit): `docs/PLATFORM_SUPPORT_MATRIX.md` and the
README table between `<!-- release-table:start -->` and
`<!-- release-table:end -->`.

## Troubleshooting

- **`c+: command not found`** — add `~/.capy/work/cplus-sdk-0.4.0/bin` to `PATH`, or
  export `CPLUS=/full/path/to/c+`.
- **`xcrun: error: invalid active developer path`** (macOS) — install the
  Command Line Tools: `xcode-select --install`.
- **Downloaded binary blocked by Gatekeeper** — remove the quarantine flag:
  `xattr -d com.apple.quarantine ~/.capy/work/cplus-sdk-0.4.0/bin/c+`.
- **`No module named pytest`** — `python3 -m pip install --user pytest`, or
  just let `scripts/test-all.sh` fall back to `unittest`.
- **A build failed** — read `build/logs/<project>-build.log`; most failures
  are a missing toolchain on `PATH`.
