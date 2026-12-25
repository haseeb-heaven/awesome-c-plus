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

- use WSL2 or Git Bash with the Linux toolchain, or
- build the C+ compiler from source on Windows.

Each project still ships a `build.ps1` for the day `c+.exe` is available: it
either builds (`.\build.ps1 -Release`) or explains why that project is not
supported on Windows yet. See the per-project READMEs.

Tools needed on any platform: `bash`, `clang` (macOS ships it; Linux
`apt install clang` / `dnf install clang`), `python3` (3.10+), and optionally
`pytest`:

```sh
python3 -m pip install --user pytest
```

## 2. Build one project

```sh
cd <category>/<project>
./build.sh --release        # or --debug; release is the default
./bin/<project>
```

`build.sh` honors `CPLUS` and prints the binary path as its last line:

```sh
CPLUS=/path/to/c+ ./build.sh --release
```

On Windows (PowerShell), when the project supports it:

```powershell
cd <category>\<project>
.\build.ps1 -Release
.\bin\<project>.exe
```

## 3. Build everything

```sh
scripts/build-all.sh                 # release build of every project
scripts/build-all.sh --debug         # debug builds
scripts/build-all.sh doom-cplus uq   # only named projects
```

The script runs every `<category>/<project>/build.sh`, continues past
failures, writes per-project logs to `build/logs/<project>-build.log`, and
prints an ok/failed summary table. It exits non-zero if any project failed.
It finds `c+` on `PATH`, via `$CPLUS`, or at `~/.capy/work/cplus-sdk/bin/c+`.

## 4. Run the tests

```sh
scripts/test-all.sh                  # every tests/<project>/
scripts/test-all.sh python-parser    # only named projects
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
current machine; the recorded results live in
`benchmarks/<project>/results.md`.

## 6. Release binaries

Every project commits a release build to
`dist/<project>/<project>-macos-arm64` (and other platforms where supported).
They are built with `--release` and can be run directly:

```sh
./dist/doom-cplus/doom-cplus-macos-arm64
```

## CI

`.github/workflows/ci.yml` runs on `macos-latest` and `ubuntu-latest` for
pushes and pull requests to `develop`: it bootstraps the toolchain with
`scripts/bootstrap-toolchain.sh`, checks the scripts, then runs
`scripts/build-all.sh` and `scripts/test-all.sh`. Build and test steps are
best-effort while the 21 projects are still landing (see the comments in the
workflow) and logs are uploaded as artifacts.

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
