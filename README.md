# C+ Apps & Games Showcase

![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)
![C+](https://img.shields.io/badge/C%2B-v0.3.3--alpha-6e40c9.svg)
![Projects: 21](https://img.shields.io/badge/projects-21-brightgreen.svg)
![Release: v1.0.0](https://img.shields.io/badge/release-v1.0.0-blue.svg)
![Platform: macOS | Linux | Windows](https://img.shields.io/badge/platform-macOS%20%7C%20Linux%20%7C%20Windows-lightgrey.svg)

Real-world CLI tools, desktop apps, AI utilities and games built in **C+** —
the memory-safe, C-compatible language from
[haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus).

Every project here is a real, working implementation with a release build, an
end-to-end test suite, measured benchmarks and screenshots. No stubs.

**⬇️ [Download v1.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v1.0.0)**
— prebuilt release binaries for every app and game (21 macOS arm64 binaries,
14 Linux x86_64 binaries, each inside a `.tar.gz` that preserves the executable
bit, plus `flock.wasm` and `SHA256SUMS.txt`).

**Jump to:** [Download](#download--releases) · [Screenshots](#screenshots) ·
[Benchmarks](#benchmarks) · [Projects](#projects) ·
[Build, test, benchmark](#build-test-benchmark)

## Download / Releases

**Prebuilt binaries are attached to [Release v1.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v1.0.0)**
— all 21 apps and games, compiled in **release** mode with C+ v0.3.3-alpha for
**macOS arm64** (Apple Silicon). Each binary is standalone and needs no
toolchain.

Every binary ships inside a `.tar.gz` (for example `uq-macos-arm64.tar.gz`).
GitHub release assets are plain downloads that always arrive as mode `0644`,
so a raw binary fails with `permission denied` until it is made executable;
a `.tar.gz` stores the Unix mode, so extracting it gives a ready-to-run file.

| Attached to v1.0.0 | Assets |
| --- | --- |
| macOS arm64 binaries (21) | [python-parser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/python-parser-macos-arm64.tar.gz) · [cplusdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplusdb-macos-arm64.tar.gz) · [rivet-actors](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/rivet-actors-macos-arm64.tar.gz) · [stillroom-backend](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/stillroom-backend-macos-arm64.tar.gz) · [catatui](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/catatui-macos-arm64.tar.gz) · [cpip](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cpip-macos-arm64.tar.gz) · [uq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/uq-macos-arm64.tar.gz) · [mu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/mu-macos-arm64.tar.gz) · [macos-computer-use](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/macos-computer-use-macos-arm64.tar.gz) · [cplus-anything](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplus-anything-macos-arm64.tar.gz) · [smoo](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/smoo-macos-arm64.tar.gz) · [red-browser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/red-browser-macos-arm64.tar.gz) · [macos-launcher](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/macos-launcher-macos-arm64.tar.gz) · [theos-reader](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/theos-reader-macos-arm64.tar.gz) · [sewing-pattern](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/sewing-pattern-macos-arm64.tar.gz) · [doom-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/doom-cplus-macos-arm64.tar.gz) · [raylib-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/raylib-cplus-macos-arm64.tar.gz) · [last-drop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/last-drop-macos-arm64.tar.gz) · [formula-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/formula-cplus-macos-arm64.tar.gz) · [marrow-diorama](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/marrow-diorama-macos-arm64.tar.gz) · [crow-flock](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/crow-flock-macos-arm64.tar.gz) |
| WebAssembly | [flock.wasm](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/flock.wasm) — the crow-flock boids core, runnable in Node or a browser |
| Checksums | [SHA256SUMS.txt](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/SHA256SUMS.txt) — SHA-256 for every asset |
| Linux x86_64 binaries (14) | [python-parser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/python-parser-linux-x86_64.tar.gz) · [cplusdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplusdb-linux-x86_64.tar.gz) · [rivet-actors](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/rivet-actors-linux-x86_64.tar.gz) · [stillroom-backend](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/stillroom-backend-linux-x86_64.tar.gz) · [cpip](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cpip-linux-x86_64.tar.gz) · [uq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/uq-linux-x86_64.tar.gz) · [mu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/mu-linux-x86_64.tar.gz) · [cplus-anything](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplus-anything-linux-x86_64.tar.gz) · [doom-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/doom-cplus-linux-x86_64.tar.gz) · [formula-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/formula-cplus-linux-x86_64.tar.gz) · [last-drop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/last-drop-linux-x86_64.tar.gz) · [marrow-diorama](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/marrow-diorama-linux-x86_64.tar.gz) · [crow-flock](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/crow-flock-linux-x86_64.tar.gz) · [catatui](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/catatui-linux-x86_64.tar.gz) (the `catatui` asset is `batatui` renamed; its macOS arm64 binary is still attached as `batatui-macos-arm64`). Not yet on Linux: `macos-computer-use`, `macos-launcher`, `red-browser`, `sewing-pattern`, `smoo`, `theos-reader`, `raylib-cplus` — the macOS-only ones; build their headless cores from source with `scripts/build-all.sh` |

### How to run a release binary

```sh
# 1. download the archive (or grab the binary from dist/<project>/ in a checkout)
gh release download v1.0.0 -R haseeb-heaven/awesome-c-plus -p 'uq-macos-arm64.tar.gz'

# 2. verify the checksum, then extract (the archive keeps the executable bit)
gh release download v1.0.0 -R haseeb-heaven/awesome-c-plus -p 'SHA256SUMS.txt'
shasum -a 256 -c SHA256SUMS.txt --ignore-missing
tar -xzf uq-macos-arm64.tar.gz

# 3. chmod +x is a safe no-op after tar, and required if you grabbed a raw binary;
#    also clear Gatekeeper's quarantine flag if needed
chmod +x uq-macos-arm64
xattr -d com.apple.quarantine uq-macos-arm64 2>/dev/null || true

# 4. run it
./uq-macos-arm64 --help
```

Every binary in `dist/<project>/` is the same build that ships in the release.
The GUI apps (`smoo`, `red-browser`, `macos-launcher`, `theos-reader`,
`sewing-pattern`) and games open a native macOS window; the other projects are
CLI tools — `--help` lists their commands.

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

21 projects across five categories — all ✅ shipped, each with a release build,
end-to-end tests, benchmarks and screenshots.

| Category | Project | What it is | Benchmark goal | Status |
| --- | --- | --- | --- | --- |
| compilers-infra | **[python-parser](compilers-infra/python-parser/README.md)** | Zero-copy C+ Python parser and AST | Parse throughput vs CPython `ast` | ✅ shipped |
| compilers-infra | **[cplusdb](compilers-infra/cplusdb/README.md)** | Single-file Git-style branching database with branch / diff / merge / restore | Branch, diff, merge and restore latency (vs `git` CLI) | ✅ shipped |
| compilers-infra | **[rivet-actors](compilers-infra/rivet-actors/README.md)** | Durable realtime actor runtime | Messages/sec and recovery time with durable actors | ✅ shipped |
| compilers-infra | **[stillroom-backend](compilers-infra/stillroom-backend/README.md)** | Minimal HTTP server | Tiny binary size and flat RSS after a post-benchmark load | ✅ shipped |
| cli-devtools | **[catatui](cli-devtools/catatui/README.md)** | Terminal UI toolkit with a double-buffered cell grid | Full-screen frame render rate (200×60 cell grid) | ✅ shipped |
| cli-devtools | **[cpip](cli-devtools/cpip/README.md)** | Fast pip-like installer using a local wheel cache | Cached-package install time vs `pip` | ✅ shipped |
| cli-devtools | **[uq](cli-devtools/uq/README.md)** | Zero-dependency YAML / JSON / XML / TOML converter | Conversion throughput and startup time | ✅ shipped |
| ai-agents | **[mu](ai-agents/mu/README.md)** | Thin LLM HTTP/SSE streaming CLI chat client | Time-to-first-token and RSS while streaming | ✅ shipped |
| ai-agents | **[macos-computer-use](ai-agents/macos-computer-use/README.md)** | macOS Accessibility / CoreGraphics automation CLI | Per-action latency for AX queries, clicks and screenshots | ✅ shipped |
| ai-agents | **[cplus-anything](ai-agents/cplus-anything/README.md)** | LLM porting skill: scripts + `SKILL.md` for translating code to idiomatic C+ | Port time and validation pass-rate on sample programs | ✅ shipped |
| apps-desktop | **[smoo](apps-desktop/smoo/README.md)** | Minimal native text editor with a piece-table buffer | Edit latency on a 100 MB file through the piece table | ✅ shipped |
| apps-desktop | **[red-browser](apps-desktop/red-browser/README.md)** | Native AppKit + WebKit browser | Tiny idle RAM and CPU footprint | ✅ shipped |
| apps-desktop | **[macos-launcher](apps-desktop/macos-launcher/README.md)** | Fuzzy hotkey app launcher | Fuzzy match latency and time-to-launch | ✅ shipped |
| apps-desktop | **[theos-reader](apps-desktop/theos-reader/README.md)** | Fast memory-mapped reading app for Theos Study Bible | Sustained 120 fps scroll, mmap startup time | ✅ shipped |
| apps-desktop | **[sewing-pattern](apps-desktop/sewing-pattern/README.md)** | Cloth simulation and pattern layout tool | Simulation step rate and frame time | ✅ shipped |
| games-3d | **[doom-cplus](games-3d/doom-cplus/README.md)** | Doom-style raycaster | Frames per second at full window resolution | ✅ shipped |
| games-3d | **[raylib-cplus](games-3d/raylib-cplus/README.md)** | raylib C ABI bindings + demos: 8080 emulator, step sequencer, mandelbrot | Demo frame rate and emulated-8080 throughput | ✅ shipped |
| games-3d | **[last-drop](games-3d/last-drop/README.md)** | 3D arena game | Frame rate / frame time at target resolution | ✅ shipped |
| games-3d | **[formula-cplus](games-3d/formula-cplus/README.md)** | Procedural racing game with 5 circuits | Frame rate on all 5 circuits | ✅ shipped |
| games-3d | **[marrow-diorama](games-3d/marrow-diorama/README.md)** | Voxel / diorama sandbox | Frame time with a large voxel scene | ✅ shipped |
| games-3d | **[crow-flock](games-3d/crow-flock/README.md)** | Boids flock simulation, native + wasm | Agents simulated per frame (native and wasm) | ✅ shipped |

## Run in the browser (WASM)

`web/index.html` is a self-contained showcase page: **5 games** render to a
canvas (doom-cplus, last-drop, formula-cplus, marrow-diorama, crow-flock) and
**6 CLI tools** run behind a small terminal (uq, python-parser, cplusdb,
mu --mock, cpip, and the crow-flock headless sim). Every `.wasm` under
`web/wasm/` is compiled from the same Modern C+ sources as the native binaries
— `c+ --emit-c`, then `clang --target=wasm32 -nostdlib` with the freestanding
mini-libc in `web/wasm_shim/` (no emscripten, no wasi-sdk).

```sh
open web/index.html                    # works straight from disk (file://)
python3 -m http.server 8000 -d web     # or any static server
web/build-wasm.sh                      # rebuild web/wasm/*.wasm + bundle.js
python3 -m unittest tests/wasm/test_wasm.py -v
```

raylib-cplus is not in the wasm set: it links raylib's native C ABI, which
needs raylib's own emscripten build for a browser target.

## Screenshots

Every app and game was launched on macOS and captured while running. Each horizontal film strip below holds one category — every cell links to the project README, and projects with a second capture get a second cell for it.

### Film strip

One horizontal reel per category — each cell links to the project README. The row scrolls sideways when it is wider than the page, like a film strip.

**compilers-infra**

<table>
<tr>
<td align="center" valign="top"><a href="compilers-infra/python-parser/README.md"><img src="docs/screenshots/python-parser/ast-output.png" width="420" alt="python-parser printing a JSON AST and a line:col error for a Python sample"></a><br><b>python-parser</b><br><sub>zero-copy Python 3 parser and AST</sub></td>
<td align="center" valign="top"><a href="compilers-infra/python-parser/README.md"><img src="docs/screenshots/python-parser/tokens-and-bench.png" width="420" alt="token stream, --bench timings and the CPython ast comparison"></a><br><b>python-parser</b><br><sub>token stream, --bench timings and the CPython ast comparison</sub></td>
<td align="center" valign="top"><a href="compilers-infra/cplusdb/README.md"><img src="docs/screenshots/cplusdb/session.png" width="420" alt="cplusdb terminal session: init, commit, branch and a three-way merge conflict"></a><br><b>cplusdb</b><br><sub>single-file Git-style database</sub></td>
<td align="center" valign="top"><a href="compilers-infra/cplusdb/README.md"><img src="docs/screenshots/cplusdb/log-diff-bench.png" width="420" alt="log, diff, verify, compact and benchmark"></a><br><b>cplusdb</b><br><sub>log, diff, verify, compact and benchmark</sub></td>
<td align="center" valign="top"><a href="compilers-infra/rivet-actors/README.md"><img src="docs/screenshots/rivet-actors/session.png" width="420" alt="rivet-actors script check, RPC session and data directory listing"></a><br><b>rivet-actors</b><br><sub>durable realtime actor runtime</sub></td>
<td align="center" valign="top"><a href="compilers-infra/rivet-actors/README.md"><img src="docs/screenshots/rivet-actors/restart-and-bench.png" width="420" alt="state replayed after a restart, plus the benchmark"></a><br><b>rivet-actors</b><br><sub>state replayed after a restart, plus the benchmark</sub></td>
<td align="center" valign="top"><a href="compilers-infra/stillroom-backend/README.md"><img src="docs/screenshots/stillroom-backend/routes.png" width="420" alt="stillroom-backend answering every HTTP route via curl, including arena stats"></a><br><b>stillroom-backend</b><br><sub>minimal HTTP/1.1 JSON server</sub></td>
<td align="center" valign="top"><a href="compilers-infra/stillroom-backend/README.md"><img src="docs/screenshots/stillroom-backend/benchmark.png" width="420" alt="startup, RSS and throughput vs the Python baseline"></a><br><b>stillroom-backend</b><br><sub>startup, RSS and throughput vs the Python baseline</sub></td>
</tr>
</table>

**cli-devtools**

<table>
<tr>
<td align="center" valign="top"><a href="cli-devtools/catatui/README.md"><img src="docs/screenshots/catatui/dashboard.png" width="420" alt="catatui live dashboard rendered as a 96x28 terminal frame"></a><br><b>catatui</b><br><sub>Ratatui-style terminal UI toolkit</sub></td>
<td align="center" valign="top"><a href="cli-devtools/catatui/README.md"><img src="docs/screenshots/catatui/gallery.png" width="420" alt="the widget gallery screen"></a><br><b>catatui</b><br><sub>the widget gallery screen</sub></td>
<td align="center" valign="top"><a href="cli-devtools/cpip/README.md"><img src="docs/screenshots/cpip/session.png" width="420" alt="cpip terminal session: install from a local wheelhouse, list, verify and uninstall"></a><br><b>cpip</b><br><sub>offline pip-like wheel installer</sub></td>
<td align="center" valign="top"><a href="cli-devtools/uq/README.md"><img src="docs/screenshots/uq/session.png" width="420" alt="uq terminal session converting JSON to YAML and TOML, running two get queries, TOML and XML to JSON, and showing a parse error"></a><br><b>uq</b><br><sub>zero-dependency multi-format converter and query tool</sub></td>
</tr>
</table>

**ai-agents**

<table>
<tr>
<td align="center" valign="top"><a href="ai-agents/mu/README.md"><img src="docs/screenshots/mu/mu-terminal.png" width="420" alt="mu terminal session: one-shot mock stream, interactive /ring and /clear"></a><br><b>mu</b><br><sub>thin LLM chat CLI over HTTP/SSE</sub></td>
<td align="center" valign="top"><a href="ai-agents/macos-computer-use/README.md"><img src="docs/screenshots/macos-computer-use/cli-terminal.png" width="420" alt="macos-computer-use CLI exercising permissions, windows, clipboard and screenshots"></a><br><b>macos-computer-use</b><br><sub>Accessibility + CoreGraphics automation CLI</sub></td>
<td align="center" valign="top"><a href="ai-agents/macos-computer-use/README.md"><img src="docs/screenshots/macos-computer-use/textedit-typed.png" width="420" alt="TextEdit scratch document typed, saved and captured by the CLI"></a><br><b>macos-computer-use</b><br><sub>TextEdit scratch document typed, saved and captured by the CLI</sub></td>
<td align="center" valign="top"><a href="ai-agents/cplus-anything/README.md"><img src="docs/screenshots/cplus-anything/cplus-anything-terminal.png" width="420" alt="cplus-anything safety checker output and differential test run"></a><br><b>cplus-anything</b><br><sub>LLM porting skill + checker + differential harness</sub></td>
</tr>
</table>

**apps-desktop**

<table>
<tr>
<td align="center" valign="top"><a href="apps-desktop/smoo/README.md"><img src="docs/screenshots/smoo/smoo-editor.png" width="420" alt="smoo native macOS text editor window editing a sample file"></a><br><b>smoo</b><br><sub>minimal native text editor</sub></td>
<td align="center" valign="top"><a href="apps-desktop/red-browser/README.md"><img src="docs/screenshots/red-browser/red-browser-start.png" width="420" alt="red-browser native AppKit browser showing its start page"></a><br><b>red-browser</b><br><sub>tiny native browser</sub></td>
<td align="center" valign="top"><a href="apps-desktop/red-browser/README.md"><img src="docs/screenshots/red-browser/red-browser-local.png" width="420" alt="a local page rendered by WebKit"></a><br><b>red-browser</b><br><sub>a local page rendered by WebKit</sub></td>
<td align="center" valign="top"><a href="apps-desktop/macos-launcher/README.md"><img src="docs/screenshots/macos-launcher/macos-launcher-query.png" width="420" alt="macos-launcher AppKit panel with the fuzzy query chr showing matching applications"></a><br><b>macos-launcher</b><br><sub>Spotlight-style fuzzy hotkey launcher</sub></td>
<td align="center" valign="top"><a href="apps-desktop/theos-reader/README.md"><img src="docs/screenshots/theos-reader/theos-reader.png" width="420" alt="theos-reader reading the sample book"></a><br><b>theos-reader</b><br><sub>fast memory-mapped reader</sub></td>
<td align="center" valign="top"><a href="apps-desktop/theos-reader/README.md"><img src="docs/screenshots/theos-reader/theos-reader-search.png" width="420" alt="search highlight for “fuzzy”"></a><br><b>theos-reader</b><br><sub>search highlight for “fuzzy”</sub></td>
<td align="center" valign="top"><a href="apps-desktop/sewing-pattern/README.md"><img src="docs/screenshots/sewing-pattern/sewing-pattern.png" width="420" alt="sewing-pattern cloth simulation preview at rest"></a><br><b>sewing-pattern</b><br><sub>cloth constraint solver and pattern layout tool</sub></td>
<td align="center" valign="top"><a href="apps-desktop/sewing-pattern/README.md"><img src="docs/screenshots/sewing-pattern/sewing-pattern-gust.png" width="420" alt="the cloth after a gust (G)"></a><br><b>sewing-pattern</b><br><sub>the cloth after a gust (G)</sub></td>
</tr>
</table>

**games-3d**

<table>
<tr>
<td align="center" valign="top"><a href="games-3d/doom-cplus/README.md"><img src="docs/screenshots/doom-cplus/doom-gameplay.png" width="420" alt="doom-cplus Doom-style raycaster gameplay window"></a><br><b>doom-cplus</b><br><sub>Doom-style software raycaster</sub></td>
<td align="center" valign="top"><a href="games-3d/raylib-cplus/README.md"><img src="docs/screenshots/raylib-cplus/raylib-cplus-demos.png" width="420" alt="raylib-cplus demos window: 8080 emulator, step sequencer and Mandelbrot renderer"></a><br><b>raylib-cplus</b><br><sub>raylib C ABI bindings + three demos</sub></td>
<td align="center" valign="top"><a href="games-3d/last-drop/README.md"><img src="docs/screenshots/last-drop/last-drop-warden.png" width="420" alt="last-drop 3D arena game, WARDEN boss fight"></a><br><b>last-drop</b><br><sub>3D arena game with three bosses</sub></td>
<td align="center" valign="top"><a href="games-3d/last-drop/README.md"><img src="docs/screenshots/last-drop/last-drop-boss2.png" width="420" alt="the LANCER boss fight"></a><br><b>last-drop</b><br><sub>the LANCER boss fight</sub></td>
<td align="center" valign="top"><a href="games-3d/formula-cplus/README.md"><img src="docs/screenshots/formula-cplus/formula-race.png" width="420" alt="formula-cplus procedural racing game on one of its five circuits"></a><br><b>formula-cplus</b><br><sub>procedural racing game with five circuits</sub></td>
<td align="center" valign="top"><a href="games-3d/marrow-diorama/README.md"><img src="docs/screenshots/marrow-diorama/marrow-diorama.png" width="420" alt="marrow-diorama voxel diorama rendered with a DDA raytracer"></a><br><b>marrow-diorama</b><br><sub>voxel / diorama sandbox</sub></td>
<td align="center" valign="top"><a href="games-3d/crow-flock/README.md"><img src="docs/screenshots/crow-flock/crow-flock.png" width="420" alt="crow-flock boids flock simulation window with 2048 simulated birds"></a><br><b>crow-flock</b><br><sub>boids flock simulation, native + wasm</sub></td>
</tr>
</table>

## Benchmarks

Every project ships a `benchmarks/<project>/bench.py` and a
[`results.md`](benchmarks/README.md) with numbers **measured on this Apple
Silicon MacBook Pro (arm64, macOS 27.2.1)** using the C+ v0.3.3-alpha release
build. Headline numbers below; each link opens the full table, method and
baseline details.

| Project | Headline measured result | Baseline / comparison | Full results |
| --- | --- | --- | --- |
| **python-parser** | In-process lex + parse + AST: **2.452 ms** on a 23 KB / 793-line file (**9.4 MB/s**); full JSON-AST subprocess 10.882 ms | CPython 3.15 `ast.parse` 3.532 ms in-process (**1.44x faster**; 2.54x faster than a CPython subprocess) | [results](benchmarks/python-parser/results.md) |
| **cplusdb** | `set` **7.74 ms**, `commit` **17.42 ms**, 500-line `diff` **37.11 ms** (medians); 200 records staged in 1.66 s | `git add` one file 22.53 ms; 200 files with git 4.76 s (**2.9x slower** than cplusdb) | [results](benchmarks/cplusdb/results.md) |
| **rivet-actors** | **24,729 msg/s** on one persistent connection, p50 29 µs / p99 157 µs; restart with 2,025-entry log → first reply **13.3 ms** | Python JSON-lines server 19,580 msg/s (**1.3x**) | [results](benchmarks/rivet-actors/results.md) |
| **stillroom-backend** | **8,205 req/s** sequential and **20,703 req/s** on 8 connections; spawn → first 200 **14.1 ms**; idle RSS 11.75 MB | Python `ThreadingHTTPServer` 5,046 / 13,141 req/s, 87.6 ms, 21.0 MB (1.6x–6.2x) | [results](benchmarks/stillroom-backend/results.md) |
| **catatui** | **1,263.8 fps** diff writer at 200×60 (621 B/frame); **6,137.2 fps** at 80×24 | Naive full redraw 982.2 fps at 200×60 (1.29x slower, 34x more bytes/frame) | [results](benchmarks/catatui/results.md) |
| **cpip** | 2,000 tiny files: **322.5 ms** fresh (**1.18x**) / 260.9 ms cached (1.05x) vs Python | 3.74 MB wheel: 171.0 ms vs 92.5 ms Python (**0.54x**, slower — own inflater + SHA-256) | [results](benchmarks/cpip/results.md) |
| **uq** | 13 MB JSON→JSON convert **727.7 ms**; field lookup 368.5 ms | `python3 json` 970.8 ms (**1.33x faster**); lookup 311.5 ms (0.85x) | [results](benchmarks/uq/results.md) |
| **mu** | Cold start **5.86 ms**, full `--mock` run 5.95 ms, peak RSS 12,048 KB | Python baseline cold start 20.00 ms (**3.4x faster**), RSS 13,024 KB | [results](benchmarks/mu/results.md) |
| **macos-computer-use** | Cold start **11.39 ms**; `windows --json` 83.51 ms; full-display screenshot **416 ms** (6.9 MB PNG); types 313 chars/s | `python3 -c pass` 25.66 ms; `screencapture -x` 313 ms | [results](benchmarks/macos-computer-use/results.md) |
| **cplus-anything** | 120 files / 2,520 lines scanned in **23 ms** (109,740 lines/s, 5,226 files/s); cold start 2.48 ms; binary 50.2 KiB | Python regex checker 315,039 lines/s (2.9x faster); `difftest` 16 cases in 47 ms (prebuilt) | [results](benchmarks/cplus-anything/results.md) |
| **smoo** | `--selftest` (150 KB insert + byte-exact round-trip) **5.38 ms**; GUI cold start **239.3 ms**; idle RSS 107,216 KB | Binary 95,032 B; idle CPU 0.0 % | [results](benchmarks/smoo/results.md) |
| **red-browser** | `--selftest` **5.59 ms**; GUI cold start **357.3 ms**; idle CPU **0.0 %**; idle RSS 112,864 KB | Binary 78,760 B | [results](benchmarks/red-browser/results.md) |
| **macos-launcher** | In-process fuzzy query **3.502 µs**; cold CLI query **7.56 ms** median over 127 apps; GUI cold start 324.3 ms; idle RSS 93,072 KB | CLI time is dominated by process start | [results](benchmarks/macos-launcher/results.md) |
| **theos-reader** | 42-row frame layout **0.200 µs** (209.8M rows/s); `--stats` 7.84 ms; GUI cold start **314.0 ms**; idle RSS 122,576 KB | Binary 97,488 B; idle CPU 0.1 % | [results](benchmarks/theos-reader/results.md) |
| **sewing-pattern** | **220.35 µs/step** — 4,538 steps/s (**~86x realtime** at 60 Hz) for 384 particles / 1,418 constraints; max stretch 1.1201; GUI cold start 370.8 ms | 20,000 steps in 4.41 s | [results](benchmarks/sewing-pattern/results.md) |
| **doom-cplus** | **180–185 fps** (5.42–5.57 ms/frame) at 960×600 software render, headless | — | [results](benchmarks/doom-cplus/results.md) |
| **raylib-cplus** | 8080 emulator **83.8M instructions/s**; step sequencer **692x realtime**; Mandelbrot **19.2M px/s** | Headless (no window / GPU) | [results](benchmarks/raylib-cplus/results.md) |
| **last-drop** | **194 fps** (5.16 ms) at 300 frames → 158 fps at 600 → **142 fps** (7.05 ms) at 1200, 960×600 raycaster | — | [results](benchmarks/last-drop/results.md) |
| **formula-cplus** | **257–300 fps** (3.89–3.33 ms/frame); 20-car physics **6.00M car-steps/s** | — | [results](benchmarks/formula-cplus/results.md) |
| **marrow-diorama** | **30.5–32.9 fps** (32.8–30.4 ms/frame) at 480×300 voxel DDA raytrace; 8-chunk mesh rebuild 1.33–1.40 ms (6.6M faces/s) | — | [results](benchmarks/marrow-diorama/results.md) |
| **crow-flock** | **465.5 steps/s** — 2.15 ms/frame, 953k boid-steps/s for 2,048 boids | **4.1x** over C+ naive O(N²), **24.9x** over Python, 0.84x of Node/V8; WASM 246.0 steps/s | [results](benchmarks/crow-flock/results.md) |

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

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for the branch model (`feature/<slug>`
→ `develop`), the project checklist, and the conventions every PR is held to.

## License

[MIT](LICENSE) © Haseeb Mir
