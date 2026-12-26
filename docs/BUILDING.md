# Building the showcase

Everything here is built with the **C+** compiler (`c+`, release
v0.3.3-alpha). C+ is a memory-safe, C-compatible language: `.cp` sources keep
the C ABI and standard headers, and may use C+ safety features where they help.

## 1. Get the compiler

### macOS / Linux

```sh
scripts/bootstrap-toolchain.sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
```

The script detects the host OS and CPU architecture, downloads the matching
`cplus-v0.3.3-alpha-<platform>-<arch>.tar.gz` asset from
[haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus/releases),
extracts it into `~/.capy/work/cplus-sdk` (override with `CPLUS_SDK_DIR`),
and prints the `PATH` line. It is idempotent — re-running it when the version
is already installed does nothing.

| Host | Release asset |
| --- | --- |
| macOS arm64 | `cplus-v0.3.3-alpha-macos-arm64.tar.gz` |
| Linux x86_64 | `cplus-v0.3.3-alpha-linux-x86_64.tar.gz` |
| Linux arm64 | `cplus-v0.3.3-alpha-linux-arm64.tar.gz` |
| macOS x86_64 | not published for v0.3.3-alpha — build from source (see below) |

Manual install (same thing the script does):

```sh
gh release download v0.3.3-alpha -R haseeb-heaven/c-plus \
  -p 'cplus-v0.3.3-alpha-macos-arm64.tar.gz' -O /tmp/cplus.tar.gz
mkdir -p ~/.capy/work/cplus-sdk
tar xzf /tmp/cplus.tar.gz -C ~/.capy/work/cplus-sdk
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
c+ --version   # C+ 0.3.3-alpha
```

No release asset for your host (macOS Intel, Windows)? Build the compiler from
source: <https://github.com/haseeb-heaven/c-plus> (the driver uses the host
Clang/LLVM), then point `CPLUS=/path/to/c+` at it.

### Windows

The v0.3.3-alpha release publishes a macOS arm64 tarball, Linux tarballs and
Linux packages, but no native Windows compiler binary yet. Options:

- use WSL2 with the Linux toolchain and the Linux binaries (quickest), or
- build the C+ compiler from source on Windows: the C+ repository's own
  `.github/workflows/release.yml` builds `windows-x86_64` on `windows-2022`
  with MSVC, CMake + Ninja and the official
  `clang+llvm-20.1.8-x86_64-pc-windows-msvc` archive
  (`cmake -G Ninja -DCPLUS_LLVM_PREFIX=...`, then `cmake --build`). That
  produces `bin\c+.exe`; put it on `PATH` or set `$env:CPLUS` to its path.

Each project ships a `build.ps1` for the day `c+.exe` is available: it either
builds (`.\build.ps1 -Release`) or explains why that project is not supported
on Windows yet. macOS-only projects (`macos-computer-use`, and the AppKit GUIs
of `smoo`, `cbrowser`, `theos-reader`, `sewing-pattern`, `macos-launcher`)
document a headless core build with `c+ build`, and `cplus-anything`'s checker
is POSIX-only. No Windows binaries are attached to GitHub Releases yet; the
`windows-x86_64` job in `.github/workflows/release.yml` is disabled and
explains what enabling it takes. See the per-project READMEs.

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

Release builds pass `--release --sanitize=none` to `c+` so they link only the
system library (`/usr/lib/libSystem.B.dylib`) plus, for windowed apps and games,
SDL3. The C+ compiler's own `--release` runtime safety checks stay enabled; only
the dynamic UBSan dylib (`libclang_rt.ubsan_osx_dynamic.dylib`) is dropped so the
binary runs on machines without a matching Clang runtime. Install SDL3 first for
the windowed apps and games:

```sh
brew install sdl3
```

## 2. Build one project

```sh
cd <group>/<project>
./build.sh --release        # or --debug; release is the default
./bin/<project>
```

`build.sh` honors `CPLUS` and prints the binary path as its last line:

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
It finds `c+` on `PATH`, via `$CPLUS`, or at `~/.capy/work/cplus-sdk/bin/c+`.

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

Every project commits a release build to
`<group>/<project>/dist/<project>-macos-arm64`. They are built with `--release`
and can be run directly:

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
gh release download v1.0.0 -R haseeb-heaven/awesome-c-plus -p 'uq-linux-x86_64.tar.gz'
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
- **Linux**: the binaries are ELF x86_64. CLI tools, servers, TUI tools and
  the games build on Linux — the games link a no-op window stub
  (`src/mac_window_stub.c`) and are driven headlessly with `--selftest`,
  `--bench`, or the CLI flags in each project README. The workflow skips
  the rest: `macos-computer-use` is macOS-only by design; `caudacity` needs
  SDL3 development files (`libsdl3-dev`) on Linux; `macos-launcher`,
  `cbrowser`, `smoo`, `theos-reader` and `sewing-pattern` compile their C+
  core on Linux but their entry point calls the AppKit `*_gui` shim, which has
  no non-macOS stub. `cinkscape` uses SDL3 + zlib instead: with `libsdl3-dev`
  and `zlib1g-dev` installed, `apps/cinkscape/build.sh` builds there and the
  CLI (`render`, `edit`, `--selftest`) runs headlessly.
- **Windows**: no `-windows-x86_64.exe` assets are published. See
  [Windows](#windows) above — the C+ v0.3.3-alpha release has no Windows
  compiler binary, so the toolchain would first have to be built from source
  with MSVC/CMake (which the C+ repository's own CI does for
  `windows-x86_64`); several projects' GUIs are also AppKit-only, and some
  `build.ps1` scripts can only build a headless core. The `windows-x86_64`
  job in `release.yml` is left disabled with the full explanation and the
  steps to enable it.

### Release pipeline

`.github/workflows/release.yml` builds the assets:

- **Triggers**: pushing a tag matching `v*`, or `workflow_dispatch` with a
  `tag` input (default `v1.0.0`; the release for that tag must already exist).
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
  (`if: always()`) merges whichever platform checksum files exist into
  `SHA256SUMS.txt`, rewrites the release body from the workflow's
  built-project lists with `scripts/render-release-notes.py`, and fails the
  run if either platform checksum file is missing.
- Expected projects per platform come from `scripts/release-matrix.json`
  (`scripts/release_projects.py expected --platform <tag>`). The Linux
  exclusions are explicit and carry a reason; the job fails if any expected
  project is missing or fails to build, so a partial release cannot ship
  silently.
- Every archive is created with `COPYFILE_DISABLE=1 tar --no-mac-metadata
  --no-xattrs` so it contains exactly one `0755` member (no AppleDouble
  `._` entries).
- README release claims are gated by `scripts/check-release-consistency.py`
  in CI: every project is linked, every release asset link exists and the
  stated per-platform binary counts match the published release.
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
`scripts/build-all.sh` and `scripts/test-all.sh`. Both steps are blocking: a
build or test failure fails the job. A separate `release-consistency` job
checks the release platform matrix, the repository README, the published
release asset list, and the release packaging tests. Logs are uploaded as
artifacts.

## Troubleshooting

- **`c+: command not found`** — add `~/.capy/work/cplus-sdk/bin` to `PATH`, or
  export `CPLUS=/full/path/to/c+`.
- **`xcrun: error: invalid active developer path`** (macOS) — install the
  Command Line Tools: `xcode-select --install`.
- **Downloaded binary blocked by Gatekeeper** — remove the quarantine flag:
  `xattr -d com.apple.quarantine ~/.capy/work/cplus-sdk/bin/c+`.
- **`No module named pytest`** — `python3 -m pip install --user pytest`, or
  just let `scripts/test-all.sh` fall back to `unittest`.
- **A build failed** — read `build/logs/<project>-build.log`; most failures
  are a missing toolchain on `PATH`.
