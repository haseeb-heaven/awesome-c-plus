# Repository conventions

This is the layout contract every project in the C+ Apps & Games Showcase
follows. The root scripts (`scripts/build-all.sh`, `scripts/test-all.sh`,
`scripts/bench-all.sh`) and CI rely on it, so keep to it when adding or
changing a project.

## Groups

Every project lives in exactly one of two top-level groups:

| Group | Scope |
| --- | --- |
| `apps` | CLI tools, developer utilities, AI utilities, parsers, databases, servers and desktop applications (plus `apps/demos/` for the C+ language demos) |
| `games` | games and graphics demos |

## Repository layout

```text
<group>/<project>/              source + scripts + README
  src/                         .cp sources (small .h/.m/.c shims allowed where an OS API needs it)
  bin/                         built binaries (git-ignored)
  build.sh                     macOS/Linux build script
  build.ps1                    Windows PowerShell build script
  run.sh                       optional launcher for the built binary
  README.md                    what it does, build/run, usage, tests, benchmark, screenshots
  dist/<project>-<os>-<arch>   release binary built with --release
tests/<project>/test_*.py      Python end-to-end tests (pytest or unittest, zero network)
tests/<project>/README.md      how to run the tests
tests/wasm/                    WebAssembly harness tests
benchmarks/<project>/bench.py  benchmark script that prints measured numbers
benchmarks/<project>/results.md  recorded numbers from this machine + baseline comparison
docs/screenshots/<project>/*.png  screenshots referenced from READMEs
docs/BUILDING.md, docs/CONVENTIONS.md, docs/overviews/
scripts/                       bootstrap, build-all, test-all, bench-all
web/                           browser WASM showcase (index.html, wasm/, wasm_shim/)
```

Rules:

- `<group>` is `apps` or `games`. `<project>` is a lowercase kebab-case name,
  unique across the repository.
- Top level is exactly `apps/`, `games/`, `benchmarks/`, `tests/` plus the
  tooling folders `docs/`, `scripts/`, `web/` and `.github/`. No new top-level
  folders.
- One folder per project: source, build scripts, README and its release binary
  (`dist/`) live under `<group>/<project>/`. Shared code is copied, not imported
  across projects.
- Scratch files, local binaries and logs never get committed (`bin/`, `build/`,
  `*.o`, `*.dSYM`, `__pycache__/`, `.pytest_cache/` are git-ignored).
- `dist/` inside each project is the one place binaries are committed: release
  builds only, no Git LFS.

## `build.sh` contract (macOS / Linux)

> The contract below is the target every new project should meet. Some older
> scripts deviate (38 ignore `--debug`, 63 do not set the `CPLUS` default); the
> generated [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md) records
> what each script currently does.


Every project ships an executable `build.sh` that:

1. Starts with `#!/usr/bin/env bash` and `set -euo pipefail`.
2. Resolves its own folder so it works from any working directory:
   `PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"`.
3. Honors the `CPLUS` environment variable as the compiler to use:
   `CPLUS="${CPLUS:-c+}"` (never hardcodes a path to `c+` or `cc`).
4. Accepts an optional mode argument: `--release` (default) or `--debug` and
   turns it into the matching `c+` flag (`c+ build src/main.cp --release -o bin/<name>`).
5. Produces the executable at `bin/<name>` inside the project folder
   (`bin/<name>.exe` is not needed on POSIX; GUI apps are plain executables too).
6. Prints the path of the built binary as the **last line of stdout**
   (`bin/<name>`), so the root scripts can show it in their summary.
7. Exits non-zero on any failure and never accesses the network.

Example skeleton:

```bash
#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-c+}"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" build "$PROJECT_DIR/src/main.cp" "$MODE" -o "$PROJECT_DIR/bin/demo"
echo "bin/demo"
```

Projects that need an Objective-C shim on macOS (AppKit/WebKit/CoreGraphics)
may compile it with `clang` inside `build.sh` and link it with the C+ output;
gate that on `uname -s = Darwin` and document the Linux/Windows fallback.

A release build also copies the binary to `<project>/dist/<project>-<os>-<arch>`.

## `build.ps1` contract (Windows)

Every project ships a `build.ps1`. It either:

- builds for real: `param([switch]$Release)`, uses `$env:CPLUS` (fallback `c+`),
  writes `bin\<name>.exe`, and prints the output path, or
- is explicitly marked unsupported: prints a clear explanation to stderr
  (why the OS API or the toolchain does not cover Windows yet) and exits non-zero.

A silent no-op is not acceptable. See [BUILDING.md](BUILDING.md) for the Windows
notes.

## Tests

- Location: `tests/<project>/test_*.py` (a `*_test.py` name is also picked up).
  The WASM harness lives in `tests/wasm/`.
- Runner: pytest when installed, otherwise `unittest` discovery. The root
  `scripts/test-all.sh` runs both forms from the repository root:
  `python3 -m pytest tests/<project>` or
  `python3 -m unittest discover -s tests/<project> -t tests/<project> -p 'test_*.py'`.
- Tests are end-to-end: they locate the repository root through
  `Path(__file__).resolve().parents[2]` and the project through
  `ROOT / "<group>" / "<project>"`, run `build.sh` if the binary is missing
  (honoring `$CPLUS`), then drive the real binary and assert real behaviour.
- Zero network access. Temp files go in `tempfile.TemporaryDirectory()`.
- Every test in `tests/<project>/` must pass on a clean checkout on macOS arm64
  before the project is merged.
- `tests/<project>/README.md` explains the run command.

## Benchmarks

- Location: `benchmarks/<project>/bench.py`, runnable with `python3 bench.py`
  from its own folder (or via `scripts/bench-all.sh`).
- It must print its measured numbers (iterations, timings, throughput, memory)
  to stdout, and label the machine it ran on.
- `benchmarks/<project>/results.md` records the numbers actually measured on
  this machine (Apple Silicon MacBook Pro, arm64, macOS) and compares against
  the baseline named in the project description where one exists.
- Never commit fabricated or estimated numbers: if something could not be
  measured, say so.

## Screenshots

- Location: `docs/screenshots/<project>/`, PNG, kebab-case names such as
  `main.png`, `gameplay.png`, `bench.png`.
- At least one screenshot per project, captured from the real running app/game.
- Referenced from the project README with a relative path
  (`../../docs/screenshots/<project>/main.png`) and from the root README
  gallery (`docs/screenshots/<project>/main.png`).

## Release binaries

- Location: `<group>/<project>/dist/<project>-<os>-<arch>`
  - `<os>`: `macos`, `linux`, `windows`
  - `<arch>`: `arm64`, `x86_64`
  - example: `games/last-drop/dist/last-drop-macos-arm64`
- Built with `--release`, executable bit kept (commit with `git update-index --chmod=+x`
  if needed), and runnable without the build tree.
- Windows binaries would carry `.exe` (`<project>-windows-x86_64.exe`).
- The macOS arm64 binary is mandatory for every project; other platforms are
  added when the project supports them.

## Branches, commits, PRs

- `develop` is the integration branch and the default branch. Work lands on
  `develop` only through pull requests from `feature/<slug>` branches.
- Never push directly to `develop`, `main` or the long-lived `feature` branch,
  and never sync `main` into `develop`.
- Commits are coherent chunks with a scope prefix: `feat(<project>): ...`,
  `docs(root): ...`, `fix(ci): ...`.
- One pull request per work thread, opened into `develop`.

## Root scripts

| Script | What it does |
| --- | --- |
| `scripts/bootstrap-toolchain.sh` | Downloads and installs C+ v0.3.3-alpha into `~/.capy/work/cplus-sdk` (or `$CPLUS_SDK_DIR`). Idempotent. |
| `scripts/build-all.sh` | Runs every `<group>/<project>/build.sh` with `--release` (default), prints an ok/failed summary. |
| `scripts/test-all.sh` | Runs pytest (or unittest discovery) for every `tests/<project>/`, prints a summary. |
| `scripts/bench-all.sh` | Runs every `benchmarks/<project>/bench.py`, prints a summary. |

All three `*-all.sh` scripts accept optional project names to filter, tolerate
missing folders, write logs to `build/logs/`, and exit non-zero if anything failed.
