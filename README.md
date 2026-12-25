# C+ Apps & Games Showcase

![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)
![C+](https://img.shields.io/badge/C%2B-v0.3.3--alpha-6e40c9.svg)
![Projects: 21](https://img.shields.io/badge/projects-21-brightgreen.svg)
![Platform: macOS | Linux | Windows](https://img.shields.io/badge/platform-macOS%20%7C%20Linux%20%7C%20Windows-lightgrey.svg)

Real-world CLI tools, desktop apps, AI utilities and games built in **C+** —
the memory-safe, C-compatible language from
[haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus).

Every project here is a real, working implementation with a release build, an
end-to-end test suite, measured benchmarks and screenshots. No stubs.

## Why C+

- **C compatibility, zero friction.** `.cp` sources include standard C headers
  unmodified; `sizeof`, struct layouts, unions, raw pointers and the C ABI are
  strictly preserved, so any C library (raylib, libc, OS frameworks) is a direct
  call away.
- **Memory safety without a rewrite.** C+ adds deterministic RAII/`drop()`
  cleanup, nullability annotations and a static safety analyser on top of C, and
  still compiles through the host Clang/LLVM backend to native binaries.
- **Built for real apps, not just demos.** These 21 projects exercise the
  language across parsers, databases, servers, TUIs, native macOS apps, games
  and WebAssembly — with numbers to prove they hold up.
- **Optional zero-heap stdlib.** When you want C++-style containers
  (`std::vector`, `std::map`, `std::string`, spans) or arena/datastack memory
  policies, the C+ SDK ships them without requiring the C++ ABI.

## Projects

21 projects across five categories. **Status** moves from 🚧 *in progress* to
✅ *shipped* as each project's pull request lands on `develop`.

| Category | Project | What it is | Benchmark goal | README | Status |
| --- | --- | --- | --- | --- | --- |
| compilers-infra | **python-parser** | Zero-copy C+ Python parser and AST | Parse throughput vs CPython `ast` | [README](compilers-infra/python-parser/README.md) | 🚧 |
| compilers-infra | **cplusdb** | Single-file Git-style branching database with branch / diff / merge / restore | Branch, diff, merge and restore latency (vs `git` CLI) | [README](compilers-infra/cplusdb/README.md) | 🚧 |
| compilers-infra | **rivet-actors** | Durable realtime actor runtime | Messages/sec and recovery time with durable actors | [README](compilers-infra/rivet-actors/README.md) | 🚧 |
| compilers-infra | **stillroom-backend** | Minimal HTTP server | Tiny binary size and flat RSS after a post-benchmark load | [README](compilers-infra/stillroom-backend/README.md) | 🚧 |
| cli-devtools | **batatui** | Terminal UI toolkit with a double-buffered cell grid | Full-screen frame render rate (200×60 cell grid) | [README](cli-devtools/batatui/README.md) | 🚧 |
| cli-devtools | **cpip** | Fast pip-like installer using a local wheel cache | Cached-package install time vs `pip` | [README](cli-devtools/cpip/README.md) | 🚧 |
| cli-devtools | **uq** | Zero-dependency YAML / JSON / XML / TOML converter | Conversion throughput and startup time | [README](cli-devtools/uq/README.md) | 🚧 |
| ai-agents | **mu** | Thin LLM HTTP/SSE streaming CLI chat client | Time-to-first-token and RSS while streaming | [README](ai-agents/mu/README.md) | 🚧 |
| ai-agents | **macos-computer-use** | macOS Accessibility / CoreGraphics automation CLI | Per-action latency for AX queries, clicks and screenshots | [README](ai-agents/macos-computer-use/README.md) | 🚧 |
| ai-agents | **cplus-anything** | LLM porting skill: scripts + `SKILL.md` for translating code to idiomatic C+ | Port time and validation pass-rate on sample programs | [README](ai-agents/cplus-anything/README.md) | 🚧 |
| apps-desktop | **smoo** | Minimal native text editor with a piece-table buffer | Edit latency on a 100 MB file through the piece table | [README](apps-desktop/smoo/README.md) | 🚧 |
| apps-desktop | **red-browser** | Native AppKit + WebKit browser | Tiny idle RAM and CPU footprint | [README](apps-desktop/red-browser/README.md) | 🚧 |
| apps-desktop | **macos-launcher** | Fuzzy hotkey app launcher | Fuzzy match latency and time-to-launch | [README](apps-desktop/macos-launcher/README.md) | 🚧 |
| apps-desktop | **theos-reader** | Fast memory-mapped reading app for Theos Study Bible | Sustained 120 fps scroll, mmap startup time | [README](apps-desktop/theos-reader/README.md) | 🚧 |
| apps-desktop | **sewing-pattern** | Cloth simulation and pattern layout tool | Simulation step rate and frame time | [README](apps-desktop/sewing-pattern/README.md) | 🚧 |
| games-3d | **doom-cplus** | Doom-style raycaster | Frames per second at full window resolution | [README](games-3d/doom-cplus/README.md) | 🚧 |
| games-3d | **raylib-cplus** | raylib C ABI bindings + demos: 8080 emulator, step sequencer, mandelbrot | Demo frame rate and emulated-8080 throughput | [README](games-3d/raylib-cplus/README.md) | 🚧 |
| games-3d | **last-drop** | 3D arena game | Frame rate / frame time at target resolution | [README](games-3d/last-drop/README.md) | 🚧 |
| games-3d | **formula-cplus** | Procedural racing game with 5 circuits | Frame rate on all 5 circuits | [README](games-3d/formula-cplus/README.md) | 🚧 |
| games-3d | **marrow-diorama** | Voxel / diorama sandbox | Frame time with a large voxel scene | [README](games-3d/marrow-diorama/README.md) | 🚧 |
| games-3d | **crow-flock** | Boids flock simulation, native + wasm | Agents simulated per frame (native and wasm) | [README](games-3d/crow-flock/README.md) | 🚧 |

## Screenshots

Every app and game is launched and verified on macOS; the captures live in
`docs/screenshots/<project>/` and are added as each project merges. Each line
below links to the project's screenshot folder — the links resolve as the
images land.

<!-- Template for inline images once a screenshot exists:
![python-parser](docs/screenshots/python-parser/main.png)
-->

**compilers-infra**

- **python-parser** — [docs/screenshots/python-parser/](docs/screenshots/python-parser/)
- **cplusdb** — [docs/screenshots/cplusdb/](docs/screenshots/cplusdb/)
- **rivet-actors** — [docs/screenshots/rivet-actors/](docs/screenshots/rivet-actors/)
- **stillroom-backend** — [docs/screenshots/stillroom-backend/](docs/screenshots/stillroom-backend/)

**cli-devtools**

- **batatui** — [docs/screenshots/batatui/](docs/screenshots/batatui/)
- **cpip** — [docs/screenshots/cpip/](docs/screenshots/cpip/)
- **uq** — [docs/screenshots/uq/](docs/screenshots/uq/)

**ai-agents**

- **mu** — [docs/screenshots/mu/](docs/screenshots/mu/)
- **macos-computer-use** — [docs/screenshots/macos-computer-use/](docs/screenshots/macos-computer-use/)
- **cplus-anything** — [docs/screenshots/cplus-anything/](docs/screenshots/cplus-anything/)

**apps-desktop**

- **smoo** — [docs/screenshots/smoo/](docs/screenshots/smoo/)
- **red-browser** — [docs/screenshots/red-browser/](docs/screenshots/red-browser/)
- **macos-launcher** — [docs/screenshots/macos-launcher/](docs/screenshots/macos-launcher/)
- **theos-reader** — [docs/screenshots/theos-reader/](docs/screenshots/theos-reader/)
- **sewing-pattern** — [docs/screenshots/sewing-pattern/](docs/screenshots/sewing-pattern/)

**games-3d**

- **doom-cplus** — [docs/screenshots/doom-cplus/](docs/screenshots/doom-cplus/)
- **raylib-cplus** — [docs/screenshots/raylib-cplus/](docs/screenshots/raylib-cplus/)
- **last-drop** — [docs/screenshots/last-drop/](docs/screenshots/last-drop/)
- **formula-cplus** — [docs/screenshots/formula-cplus/](docs/screenshots/formula-cplus/)
- **marrow-diorama** — [docs/screenshots/marrow-diorama/](docs/screenshots/marrow-diorama/)
- **crow-flock** — [docs/screenshots/crow-flock/](docs/screenshots/crow-flock/)

## Build, test, benchmark

Requires the C+ compiler (v0.3.3-alpha) and Python 3. On macOS and Linux:

```sh
# 1. install the toolchain into ~/.capy/work/cplus-sdk (idempotent)
scripts/bootstrap-toolchain.sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"

# 2. build every project (release) — or build one:
scripts/build-all.sh
cd games-3d/doom-cplus && ./build.sh --release

# 3. run the end-to-end tests
scripts/test-all.sh

# 4. run the benchmarks
scripts/bench-all.sh
```

Each `build.sh` honors `CPLUS=/path/to/c+` and writes its binary to
`bin/<project>`. All three `*-all.sh` scripts accept project names to filter
(`scripts/build-all.sh uq mu`), log to `build/logs/`, and print an ok/failed
summary.

**Windows:** each project ships a `build.ps1` (functional or clearly marked
unsupported for that OS API). See [docs/BUILDING.md](docs/BUILDING.md) for the
platform note — a native Windows C+ compiler binary is not published for
v0.3.3-alpha yet.

Full instructions (toolchain download, single project, tests without pytest,
troubleshooting) are in [docs/BUILDING.md](docs/BUILDING.md). The layout and
build-script contract are in [docs/CONVENTIONS.md](docs/CONVENTIONS.md).

## Repository structure

```text
.
├── compilers-infra/         python-parser · cplusdb · rivet-actors · stillroom-backend
├── cli-devtools/            batatui · cpip · uq
├── ai-agents/               mu · macos-computer-use · cplus-anything
├── apps-desktop/            smoo · red-browser · macos-launcher · theos-reader · sewing-pattern
├── games-3d/                doom-cplus · raylib-cplus · last-drop · formula-cplus · marrow-diorama · crow-flock
├── tests/<project>/         Python end-to-end tests (test_*.py)
├── benchmarks/<project>/    bench.py + results.md (measured numbers)
├── docs/
│   ├── BUILDING.md          toolchain, build, test, benchmark guide
│   ├── CONVENTIONS.md       layout and build-script contract
│   └── screenshots/<project>/  screenshots
├── dist/<project>/          release binaries: <project>-<os>-<arch>
├── scripts/                 bootstrap-toolchain.sh · build-all.sh · test-all.sh · bench-all.sh
├── .github/workflows/ci.yml macOS + Linux CI
├── CONTRIBUTING.md
└── LICENSE                  MIT
```

Inside a project folder: `src/` (`.cp` sources), `build.sh`, `build.ps1`,
`run.sh`, `README.md`, and `bin/` (git-ignored build output).

## Releases

Release builds live in `dist/<project>/` and are committed with the source
(no Git LFS), named `<project>-<os>-<arch>`:

| Artifact | Where |
| --- | --- |
| `dist/<project>/<project>-macos-arm64` | Prebuilt release binary for every project (Apple Silicon) |
| `dist/<project>/<project>-linux-<arch>` | Added where the project supports Linux |
| `dist/<project>/<project>-windows-x86_64.exe` | Added where the project supports Windows |

```sh
./dist/uq/uq-macos-arm64 --help
```

Tagged **GitHub Releases** bundle the same binaries for download. Each project
README lists the artifacts it ships and how to run them.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for the branch model (`feature/<slug>`
→ `develop`), the project checklist, and the conventions every PR is held to.

## License

[MIT](LICENSE) © Haseeb Mir
