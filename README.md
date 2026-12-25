# C+ Apps & Games Showcase

![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)
![C+](https://img.shields.io/badge/C%2B-v0.3.3--alpha-6e40c9.svg)
![Projects: 41](https://img.shields.io/badge/projects-41-brightgreen.svg)
![Release: v1.0.0](https://img.shields.io/badge/release-v1.0.0-blue.svg)
![Platform: macOS | Linux | Windows](https://img.shields.io/badge/platform-macOS%20%7C%20Linux%20%7C%20Windows-lightgrey.svg)

Real-world CLI tools, desktop apps, AI utilities and games built in **C+** —
the memory-safe, C-compatible language from
[haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus).

Every project here is a real, working implementation with a release build, an
end-to-end test suite, measured benchmarks and screenshots. No stubs.

**⬇️ [Download v1.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v1.0.0)**
— prebuilt release binaries for every app and game (21 macOS arm64 binaries,
plus `flock.wasm` and `SHA256SUMS.txt`).

**Jump to:** [Download](#download--releases) · [Screenshots](#screenshots) ·
[Benchmarks](#benchmarks) · [Projects](#projects) ·
[Build, test, benchmark](#build-test-benchmark)

## Download / Releases

**Prebuilt binaries are attached to [Release v1.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v1.0.0)**
— all 41 apps and games, compiled in **release** mode with C+ v0.3.3-alpha for
**macOS arm64** (Apple Silicon). Each binary is standalone and needs no
toolchain.

| Attached to v1.0.0 | Assets |
| --- | --- |
| macOS arm64 binaries (21) | [python-parser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/python-parser-macos-arm64) · [cplusdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplusdb-macos-arm64) · [rivet-actors](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/rivet-actors-macos-arm64) · [stillroom-backend](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/stillroom-backend-macos-arm64) · [catatui](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/catatui-macos-arm64) · [cpip](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cpip-macos-arm64) · [uq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/uq-macos-arm64) · [mu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/mu-macos-arm64) · [macos-computer-use](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/macos-computer-use-macos-arm64) · [cplus-anything](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplus-anything-macos-arm64) · [smoo](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/smoo-macos-arm64) · [red-browser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/red-browser-macos-arm64) · [macos-launcher](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/macos-launcher-macos-arm64) · [theos-reader](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/theos-reader-macos-arm64) · [sewing-pattern](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/sewing-pattern-macos-arm64) · [doom-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/doom-cplus-macos-arm64) · [raylib-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/raylib-cplus-macos-arm64) · [last-drop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/last-drop-macos-arm64) · [formula-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/formula-cplus-macos-arm64) · [marrow-diorama](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/marrow-diorama-macos-arm64) · [crow-flock](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/crow-flock-macos-arm64) |
| WebAssembly | [flock.wasm](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/flock.wasm) — the crow-flock boids core, runnable in Node or a browser |
| Checksums | [SHA256SUMS.txt](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/SHA256SUMS.txt) — SHA-256 for every asset |
| Linux binaries | Not in v1.0.0 yet — build from source with `scripts/build-all.sh`, or check the [releases page](https://github.com/haseeb-heaven/awesome-c-plus/releases) for newer multi-OS builds |

### How to run a release binary

```sh
# 1. download the binary (or grab it from dist/<project>/ in a checkout)
gh release download v1.0.0 -R haseeb-heaven/awesome-c-plus -p 'uq-macos-arm64'

# 2. make it executable, clear Gatekeeper's quarantine flag if needed
chmod +x uq-macos-arm64
xattr -d com.apple.quarantine uq-macos-arm64 2>/dev/null || true

# 3. verify the checksum (from SHA256SUMS.txt) and run it
gh release download v1.0.0 -R haseeb-heaven/awesome-c-plus -p 'SHA256SUMS.txt'
shasum -a 256 -c SHA256SUMS.txt --ignore-missing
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
- **Built for real apps, not just demos.** These 41 projects exercise the
  language across parsers, databases, servers, TUIs, native macOS apps, games
  and WebAssembly — with numbers to prove they hold up.
- **Optional zero-heap stdlib.** When you want C++-style containers
  (`std::vector`, `std::map`, `std::string`, spans) or arena/datastack memory
  policies, the C+ SDK ships them without requiring the C++ ABI.

## Projects

41 projects across five categories — all ✅ shipped, each with a release build,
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
| cli-devtools | **[cawk](cli-devtools/cawk/README.md)** | AWK core: Blood bawk 0.1.3 port | Fixed-corpus throughput vs bawk | ✅ shipped |
| cli-devtools | **[cjq](cli-devtools/cjq/README.md)** | JSON query tool: Blood bjq 0.1.2 port | Fixed-corpus throughput vs bjq | ✅ shipped |
| cli-devtools | **[ctools](cli-devtools/ctools/README.md)** | Drop-in PATH shims and aliases: Blood blood-tools 0.2.1 port | Shim generation time vs blood-tools | ✅ shipped |
| cli-devtools | **[cgrep](cli-devtools/cgrep/README.md)** | Code searcher: Blood bgrep 0.1.9 port | Fixed-corpus throughput vs bgrep | ✅ shipped |
| cli-devtools | **[cfd](cli-devtools/cfd/README.md)** | File finder: Blood bfd 0.1.5 port | Fixed-corpus traversal vs bfd | ✅ shipped |
| cli-devtools | **[cdu](cli-devtools/cdu/README.md)** | Disk-usage analyzer: Blood bdu 0.1.3 port | Fixed-corpus scan vs bdu | ✅ shipped |
| ai-agents | **[mu](ai-agents/mu/README.md)** | Thin LLM HTTP/SSE streaming CLI chat client | Time-to-first-token and RSS while streaming | ✅ shipped |
| ai-agents | **[macos-computer-use](ai-agents/macos-computer-use/README.md)** | macOS Accessibility / CoreGraphics automation CLI | Per-action latency for AX queries, clicks and screenshots | ✅ shipped |
| ai-agents | **[cplus-anything](ai-agents/cplus-anything/README.md)** | LLM porting skill: scripts + `SKILL.md` for translating code to idiomatic C+ | Port time and validation pass-rate on sample programs | ✅ shipped |
| apps-desktop | **[smoo](apps-desktop/smoo/README.md)** | Minimal native text editor with a piece-table buffer | Edit latency on a 100 MB file through the piece table | ✅ shipped |
| apps-desktop | **[red-browser](apps-desktop/red-browser/README.md)** | Native AppKit + WebKit browser | Tiny idle RAM and CPU footprint | ✅ shipped |
| apps-desktop | **[macos-launcher](apps-desktop/macos-launcher/README.md)** | Fuzzy hotkey app launcher | Fuzzy match latency and time-to-launch | ✅ shipped |
| apps-desktop | **[theos-reader](apps-desktop/theos-reader/README.md)** | Fast memory-mapped reading app for Theos Study Bible | Sustained 120 fps scroll, mmap startup time | ✅ shipped |
| apps-desktop | **[sewing-pattern](apps-desktop/sewing-pattern/README.md)** | Cloth simulation and pattern layout tool | Simulation step rate and frame time | ✅ shipped |
| apps-desktop | **[cedit](apps-desktop/cedit/README.md)** | SDL3 Markdown editor with source/split/preview, highlighting, outline and HTML export | Headless Markdown export time | ✅ shipped |
| apps-desktop | **[nuklear-gui](apps-desktop/nuklear-gui/README.md)** | Real Nuklear GUI application on SDL3 | Headless GUI proof run time | ✅ shipped |
| apps-desktop | **[microui](apps-desktop/microui/README.md)** | microui calculator and notes GUI on SDL3 | Headless GUI proof run time | ✅ shipped |
| apps-desktop | **[olive-demo](apps-desktop/olive-demo/README.md)** | olive.c 2D software renderer still frames and SDL3 demo | Deterministic frame render time | ✅ shipped |
| apps-desktop | **[stb-demos](apps-desktop/stb-demos/README.md)** | stb image and TrueType text demos | Image and text poster run time | ✅ shipped |
| apps-desktop | **[calculator](apps-desktop/calculator/README.md)** | Expression calculator: CLI, ANSI TUI and Nuklear GUI | Proof mode run time | ✅ shipped |
| apps-desktop | **[media-proofs](apps-desktop/media-proofs/README.md)** | image, text, audio and video C+ media proofs | Per-app proof run time | ✅ shipped |
| games-3d | **[doom-cplus](games-3d/doom-cplus/README.md)** | Doom-style raycaster | Frames per second at full window resolution | ✅ shipped |
| games-3d | **[raylib-cplus](games-3d/raylib-cplus/README.md)** | raylib C ABI bindings + demos: 8080 emulator, step sequencer, mandelbrot | Demo frame rate and emulated-8080 throughput | ✅ shipped |
| games-3d | **[last-drop](games-3d/last-drop/README.md)** | 3D arena game | Frame rate / frame time at target resolution | ✅ shipped |
| games-3d | **[formula-cplus](games-3d/formula-cplus/README.md)** | Procedural racing game with 5 circuits | Frame rate on all 5 circuits | ✅ shipped |
| games-3d | **[marrow-diorama](games-3d/marrow-diorama/README.md)** | Voxel / diorama sandbox | Frame time with a large voxel scene | ✅ shipped |
| games-3d | **[crow-flock](games-3d/crow-flock/README.md)** | Boids flock simulation, native + wasm | Agents simulated per frame (native and wasm) | ✅ shipped |
| games-3d | **[doom-bloom](games-3d/doom-bloom/README.md)** | DOOM (shareware episode 1) engine port of BLOOM with SDL3 host | Headless proof simulation tics/sec | ✅ shipped |
| games-3d | **[snake](games-3d/snake/README.md)** | SDL3 Snake game with audio | Headless proof run time | ✅ shipped |
| games-3d | **[maze-3d](games-3d/maze-3d/README.md)** | raylib first-person 3D maze game | Raylib proof run time | ✅ shipped |
| games-3d | **[tic-tac-toe](games-3d/tic-tac-toe/README.md)** | CLI tic-tac-toe game | Proof run time | ✅ shipped |
| games-3d | **[pacman](games-3d/pacman/README.md)** | Pac-Man port on sokol (Metal/OpenGL) | 90-frame headless proof run | ✅ shipped |
| games-3d | **[retro-maze-3d](games-3d/retro-maze-3d/README.md)** | Retro Maze 3D port on raylib | 45-frame headless proof run | ✅ shipped |
| games-3d | **[sokol-demos](games-3d/sokol-demos/README.md)** | sokol OpenGL triangle and cube demos | Proof render run time | ✅ shipped |

## Screenshots

Every app and game was launched on macOS and captured while running. Start with the horizontal film strip below, then scroll the full-size captures further down — each entry has a quick lede, the full-size capture(s) from `docs/screenshots/<project>/`, and a link to the project README.

### Film strip

One horizontal reel per category — each cell links to the project README. The row scrolls sideways when it is wider than the page, like a film strip.

**compilers-infra**

<table>
<tr>
<td align="center" valign="top"><a href="compilers-infra/python-parser/README.md"><img src="docs/screenshots/python-parser/ast-output.png" width="420" alt="python-parser printing a JSON AST and a line:col error for a Python sample"></a><br><b>python-parser</b><br><sub>zero-copy Python 3 parser and AST</sub></td>
<td align="center" valign="top"><a href="compilers-infra/cplusdb/README.md"><img src="docs/screenshots/cplusdb/session.png" width="420" alt="cplusdb terminal session: init, commit, branch and a three-way merge conflict"></a><br><b>cplusdb</b><br><sub>single-file Git-style database</sub></td>
<td align="center" valign="top"><a href="compilers-infra/rivet-actors/README.md"><img src="docs/screenshots/rivet-actors/session.png" width="420" alt="rivet-actors script check, RPC session and data directory listing"></a><br><b>rivet-actors</b><br><sub>durable realtime actor runtime</sub></td>
<td align="center" valign="top"><a href="compilers-infra/stillroom-backend/README.md"><img src="docs/screenshots/stillroom-backend/routes.png" width="420" alt="stillroom-backend answering every HTTP route via curl, including arena stats"></a><br><b>stillroom-backend</b><br><sub>minimal HTTP/1.1 JSON server</sub></td>
</tr>
</table>

**cli-devtools**

<table>
<tr>
<td align="center" valign="top"><a href="cli-devtools/catatui/README.md"><img src="docs/screenshots/catatui/dashboard.png" width="420" alt="catatui live dashboard rendered as a 96x28 terminal frame"></a><br><b>catatui</b><br><sub>Ratatui-style terminal UI toolkit</sub></td>
<td align="center" valign="top"><a href="cli-devtools/cpip/README.md"><img src="docs/screenshots/cpip/session.png" width="420" alt="cpip terminal session: install from a local wheelhouse, list, verify and uninstall"></a><br><b>cpip</b><br><sub>offline pip-like wheel installer</sub></td>
<td align="center" valign="top"><a href="cli-devtools/uq/README.md"><img src="docs/screenshots/uq/session.png" width="420" alt="uq terminal session converting JSON to YAML and TOML, running two get queries, TOML and XML to JSON, and showing a parse error"></a><br><b>uq</b><br><sub>zero-dependency multi-format converter and query tool</sub></td>
<td align="center" valign="top"><a href="cli-devtools/cawk/README.md"><img src="docs/screenshots/cawk/session.png" width="420" alt="cawk terminal session running an AWK aggregation and version check"></a><br><b>cawk</b><br><sub>AWK core</sub></td>
<td align="center" valign="top"><a href="cli-devtools/cjq/README.md"><img src="docs/screenshots/cjq/session.png" width="420" alt="cjq terminal session querying JSON with jq-style filters"></a><br><b>cjq</b><br><sub>JSON query tool</sub></td>
<td align="center" valign="top"><a href="cli-devtools/ctools/README.md"><img src="docs/screenshots/ctools/session.png" width="420" alt="ctools terminal session initializing zsh aliases, writing shims and printing status JSON"></a><br><b>ctools</b><br><sub>Drop-in PATH shims and aliases</sub></td>
<td align="center" valign="top"><a href="cli-devtools/cgrep/README.md"><img src="docs/screenshots/cgrep/session.png" width="420" alt="cgrep terminal session searching a fixture tree"></a><br><b>cgrep</b><br><sub>Code searcher</sub></td>
<td align="center" valign="top"><a href="cli-devtools/cfd/README.md"><img src="docs/screenshots/cfd/session.png" width="420" alt="cfd terminal session finding files by type and literal pattern"></a><br><b>cfd</b><br><sub>File finder</sub></td>
<td align="center" valign="top"><a href="cli-devtools/cdu/README.md"><img src="docs/screenshots/cdu/session.png" width="420" alt="cdu terminal session reporting apparent sizes"></a><br><b>cdu</b><br><sub>Disk-usage analyzer</sub></td>
</tr>
</table>

**ai-agents**

<table>
<tr>
<td align="center" valign="top"><a href="ai-agents/mu/README.md"><img src="docs/screenshots/mu/mu-terminal.png" width="420" alt="mu terminal session: one-shot mock stream, interactive /ring and /clear"></a><br><b>mu</b><br><sub>thin LLM chat CLI over HTTP/SSE</sub></td>
<td align="center" valign="top"><a href="ai-agents/macos-computer-use/README.md"><img src="docs/screenshots/macos-computer-use/cli-terminal.png" width="420" alt="macos-computer-use CLI exercising permissions, windows, clipboard and screenshots"></a><br><b>macos-computer-use</b><br><sub>Accessibility + CoreGraphics automation CLI</sub></td>
<td align="center" valign="top"><a href="ai-agents/cplus-anything/README.md"><img src="docs/screenshots/cplus-anything/cplus-anything-terminal.png" width="420" alt="cplus-anything safety checker output and differential test run"></a><br><b>cplus-anything</b><br><sub>LLM porting skill + checker + differential harness</sub></td>
</tr>
</table>

**apps-desktop**

<table>
<tr>
<td align="center" valign="top"><a href="apps-desktop/smoo/README.md"><img src="docs/screenshots/smoo/smoo-editor.png" width="420" alt="smoo native macOS text editor window editing a sample file"></a><br><b>smoo</b><br><sub>minimal native text editor</sub></td>
<td align="center" valign="top"><a href="apps-desktop/red-browser/README.md"><img src="docs/screenshots/red-browser/red-browser-start.png" width="420" alt="red-browser native AppKit browser showing its start page"></a><br><b>red-browser</b><br><sub>tiny native browser</sub></td>
<td align="center" valign="top"><a href="apps-desktop/macos-launcher/README.md"><img src="docs/screenshots/macos-launcher/macos-launcher-query.png" width="420" alt="macos-launcher AppKit panel with the fuzzy query chr showing matching applications"></a><br><b>macos-launcher</b><br><sub>Spotlight-style fuzzy hotkey launcher</sub></td>
<td align="center" valign="top"><a href="apps-desktop/theos-reader/README.md"><img src="docs/screenshots/theos-reader/theos-reader.png" width="420" alt="theos-reader reading the sample book"></a><br><b>theos-reader</b><br><sub>fast memory-mapped reader</sub></td>
<td align="center" valign="top"><a href="apps-desktop/sewing-pattern/README.md"><img src="docs/screenshots/sewing-pattern/sewing-pattern.png" width="420" alt="sewing-pattern cloth simulation preview at rest"></a><br><b>sewing-pattern</b><br><sub>cloth constraint solver and pattern layout tool</sub></td>
<td align="center" valign="top"><a href="apps-desktop/cedit/README.md"><img src="docs/screenshots/cedit/split.png" width="420" alt="cedit split view with highlighted Markdown source, preview and heading outline"></a><br><b>cedit</b><br><sub>SDL3 Markdown editor with source/split/preview</sub></td>
<td align="center" valign="top"><a href="apps-desktop/nuklear-gui/README.md"><img src="docs/screenshots/nuklear-gui/nuklear_gui.png" width="420" alt="Nuklear GUI window with buttons, slider, checkbox and text field"></a><br><b>nuklear-gui</b><br><sub>Real Nuklear GUI application on SDL3</sub></td>
<td align="center" valign="top"><a href="apps-desktop/microui/README.md"><img src="docs/screenshots/microui/microui.png" width="420" alt="microui immediate-mode GUI window rendered with SDL3"></a><br><b>microui</b><br><sub>microui calculator and notes GUI on SDL3</sub></td>
<td align="center" valign="top"><a href="apps-desktop/olive-demo/README.md"><img src="docs/screenshots/olive-demo/frame.png" width="420" alt="olive.c software-rendered 2D triangle frame"></a><br><b>olive-demo</b><br><sub>olive.c 2D software renderer still frames and SDL3 demo</sub></td>
<td align="center" valign="top"><a href="apps-desktop/stb-demos/README.md"><img src="docs/screenshots/stb-demos/stb_image_plasma.png" width="420" alt="stb_image plasma demo rendered to PNG"></a><br><b>stb-demos</b><br><sub>stb image and TrueType text demos</sub></td>
<td align="center" valign="top"><a href="apps-desktop/calculator/README.md"><img src="docs/screenshots/calculator/calculator_gui.png" width="420" alt="Nuklear calculator GUI after 2+3*4 = 14"></a><br><b>calculator</b><br><sub>Expression calculator</sub></td>
<td align="center" valign="top"><a href="apps-desktop/media-proofs/README.md"><img src="docs/screenshots/media-proofs/text_proof.png" width="420" alt="TrueType text rasterised by stdlib/text.hp"></a><br><b>media-proofs</b><br><sub>image</sub></td>
</tr>
</table>

**games-3d**

<table>
<tr>
<td align="center" valign="top"><a href="games-3d/doom-cplus/README.md"><img src="docs/screenshots/doom-cplus/doom-gameplay.png" width="420" alt="doom-cplus Doom-style raycaster gameplay window"></a><br><b>doom-cplus</b><br><sub>Doom-style software raycaster</sub></td>
<td align="center" valign="top"><a href="games-3d/raylib-cplus/README.md"><img src="docs/screenshots/raylib-cplus/raylib-cplus-demos.png" width="420" alt="raylib-cplus demos window: 8080 emulator, step sequencer and Mandelbrot renderer"></a><br><b>raylib-cplus</b><br><sub>raylib C ABI bindings + three demos</sub></td>
<td align="center" valign="top"><a href="games-3d/last-drop/README.md"><img src="docs/screenshots/last-drop/last-drop-warden.png" width="420" alt="last-drop 3D arena game, WARDEN boss fight"></a><br><b>last-drop</b><br><sub>3D arena game with three bosses</sub></td>
<td align="center" valign="top"><a href="games-3d/formula-cplus/README.md"><img src="docs/screenshots/formula-cplus/formula-race.png" width="420" alt="formula-cplus procedural racing game on one of its five circuits"></a><br><b>formula-cplus</b><br><sub>procedural racing game with five circuits</sub></td>
<td align="center" valign="top"><a href="games-3d/marrow-diorama/README.md"><img src="docs/screenshots/marrow-diorama/marrow-diorama.png" width="420" alt="marrow-diorama voxel diorama rendered with a DDA raytracer"></a><br><b>marrow-diorama</b><br><sub>voxel / diorama sandbox</sub></td>
<td align="center" valign="top"><a href="games-3d/crow-flock/README.md"><img src="docs/screenshots/crow-flock/crow-flock.png" width="420" alt="crow-flock boids flock simulation window with 2048 simulated birds"></a><br><b>crow-flock</b><br><sub>boids flock simulation, native + wasm</sub></td>
<td align="center" valign="top"><a href="games-3d/doom-bloom/README.md"><img src="docs/screenshots/doom-bloom/doom.png" width="420" alt="doom-bloom engine rendering a DOOM map frame"></a><br><b>doom-bloom</b><br><sub>DOOM (shareware episode 1) engine port of BLOOM with SDL3 host</sub></td>
<td align="center" valign="top"><a href="games-3d/snake/README.md"><img src="docs/screenshots/snake/snake_gui.png" width="420" alt="Snake game running in an SDL3 window"></a><br><b>snake</b><br><sub>SDL3 Snake game with audio</sub></td>
<td align="center" valign="top"><a href="games-3d/maze-3d/README.md"><img src="docs/screenshots/maze-3d/maze3d_gui.png" width="420" alt="Maze 3D first-person corridor with exit cube"></a><br><b>maze-3d</b><br><sub>raylib first-person 3D maze game</sub></td>
<td align="center" valign="top"><a href="games-3d/tic-tac-toe/README.md"><img src="docs/screenshots/tic-tac-toe/session.png" width="420" alt="tic-tac-toe proof output"></a><br><b>tic-tac-toe</b><br><sub>CLI tic-tac-toe game</sub></td>
<td align="center" valign="top"><a href="games-3d/pacman/README.md"><img src="docs/screenshots/pacman/pacman.gif" width="420" alt="Pac-Man gameplay animation"></a><br><b>pacman</b><br><sub>Pac-Man port on sokol (Metal/OpenGL)</sub></td>
<td align="center" valign="top"><a href="games-3d/retro-maze-3d/README.md"><img src="docs/screenshots/retro-maze-3d/retro_maze_3d.gif" width="420" alt="Retro Maze 3D gameplay animation"></a><br><b>retro-maze-3d</b><br><sub>Retro Maze 3D port on raylib</sub></td>
<td align="center" valign="top"><a href="games-3d/sokol-demos/README.md"><img src="docs/screenshots/sokol-demos/sokol_cube.png" width="420" alt="sokol cube demo rendered through OpenGL"></a><br><b>sokol-demos</b><br><sub>sokol OpenGL triangle and cube demos</sub></td>
</tr>
</table>

### Full-size captures

Every app and game was launched on macOS and captured while running. Each entry below is a quick lede, the full-size capture(s) from `docs/screenshots/<project>/`, and a link to the project README.

#### compilers-infra

##### python-parser — zero-copy Python 3 parser and AST

> `python-parser` lexes and parses Python 3 source straight into a JSON or S-expression AST. Every token and AST literal is a zero-copy `Slice` into the source read once, and nodes are carved from a chunked bump arena, so a 1,000-line file costs a handful of `malloc`s. On this Mac it parses in-process in 2.45 ms — 1.44x faster than CPython's own `ast.parse`.

<img src="docs/screenshots/python-parser/ast-output.png" width="900" alt="python-parser printing a JSON AST and a line:col error for a Python sample">

*JSON / S-expression AST output and a `line:col` error.*

<img src="docs/screenshots/python-parser/tokens-and-bench.png" width="900" alt="python-parser token stream, --bench timings and comparison against CPython ast">

*Token stream, `--bench` timings and the CPython comparison.*

[Read the python-parser README →](compilers-infra/python-parser/README.md)

---

##### cplusdb — single-file Git-style database

> `cplusdb` folds a complete Git-style workflow into one `.cdb` file: content-addressed blobs, snapshot commits, branches, three-way merges with a conflict report, diffs, restore, log and an interactive shell. Staging 200 records takes 1.66 s against git's 4.76 s, and a commit lands in 17 ms.

<img src="docs/screenshots/cplusdb/session.png" width="900" alt="cplusdb terminal session: init, commit, branch and a three-way merge conflict">

*init → commit → branch → 3-way merge conflict.*

<img src="docs/screenshots/cplusdb/log-diff-bench.png" width="900" alt="cplusdb log, diff, verify, compact and benchmark output">

*Log, diff, verify, compact and benchmark.*

[Read the cplusdb README →](compilers-infra/cplusdb/README.md)

---

##### rivet-actors — durable realtime actor runtime

> `rivet-actors` runs actors declared in a small `.rvt` script — named state fields, message handlers and timers — and makes them durable by appending every applied message to an on-disk log. Restart the process and the actors replay back to exactly where they left off; a single-threaded `poll()` loop serves a TCP JSON-lines RPC at 24,729 msg/s.

<img src="docs/screenshots/rivet-actors/session.png" width="900" alt="rivet-actors script check, RPC session and data directory listing">

*Script check, RPC session, data directory.*

<img src="docs/screenshots/rivet-actors/restart-and-bench.png" width="900" alt="rivet-actors replaying actor state after a restart and running its benchmark">

*State replayed after a restart, and the benchmark.*

[Read the rivet-actors README →](compilers-infra/rivet-actors/README.md)

---

##### stillroom-backend — minimal HTTP/1.1 JSON server

> `stillroom` is a single-threaded HTTP/1.1 JSON backend built around one preallocated request arena that is reset — not freed — after every response. Steady-state handling does no heap allocation and RSS stays flat at ~11.6 MB while it serves 8,205 req/s on one connection and 20,703 req/s across eight.

<img src="docs/screenshots/stillroom-backend/routes.png" width="900" alt="stillroom-backend answering every HTTP route via curl, including arena stats">

*Every route via curl, including arena stats.*

<img src="docs/screenshots/stillroom-backend/benchmark.png" width="900" alt="stillroom-backend startup, RSS and throughput benchmark against a Python ThreadingHTTPServer">

*Startup / RSS / throughput versus the Python baseline.*

[Read the stillroom-backend README →](compilers-infra/stillroom-backend/README.md)

---

#### cli-devtools

##### catatui — Ratatui-style terminal UI toolkit

> `catatui` is a Ratatui-style terminal UI toolkit: a double-buffered cell grid in a flat arena, an ANSI diff writer that emits only the cells that changed, composable widgets and a resource-managed terminal guard. It ships a live dashboard demo, a snapshot mode for tests and CI, and renders 2,000 dashboard frames at 1,263.8 fps on a 200×60 grid while sending 34x fewer bytes than a full redraw.

<img src="docs/screenshots/catatui/dashboard.png" width="900" alt="catatui live dashboard rendered as a 96x28 terminal frame">

*Live dashboard frame 42 at 96×28 cells.*

<img src="docs/screenshots/catatui/gallery.png" width="900" alt="catatui widget gallery screen showing every widget">

*The widget gallery screen.*

[Read the catatui README →](cli-devtools/catatui/README.md)

---

##### cpip — offline pip-like wheel installer

> `cpip` is a single-binary, offline pip subset for local wheelhouses: it reads a wheel's `METADATA` and `RECORD`, verifies every SHA-256, extracts the files into a target directory and keeps a JSON installed manifest for `list`, `uninstall` and `verify`. Everything — ZIP reader, DEFLATE inflater, SHA-256, base64, JSON and CSV parsing — is written from scratch in C+ with no libraries.

<img src="docs/screenshots/cpip/session.png" width="900" alt="cpip terminal session: install from a local wheelhouse, list, verify and uninstall">

*Terminal session: install, list, verify, uninstall.*

[Read the cpip README →](cli-devtools/cpip/README.md)

---

##### uq — zero-dependency multi-format converter and query tool

> `uq` parses JSON, YAML, TOML and XML into one arena-allocated node tree, writes that tree back out in any of the four formats, and answers dotted-path queries like `uq get records[30000].payload`. One self-contained binary with zero dependencies converts a 13 MB JSON document in 728 ms — 1.33x faster than Python's C-backed `json` module.

<img src="docs/screenshots/uq/session.png" width="900" alt="uq terminal session converting JSON to YAML and TOML, running two get queries, TOML and XML to JSON, and showing a parse error">

*JSON→YAML, two `get` queries, TOML→JSON, XML→JSON and a parse error.*

[Read the uq README →](cli-devtools/uq/README.md)

---

#### ai-agents

##### mu — thin LLM chat CLI over HTTP/SSE

> `mu` is a single-binary terminal chat client for any OpenAI-compatible `/chat/completions` SSE endpoint. It streams tokens as they arrive, keeps recent context in a fixed-size ring buffer, appends every turn to a JSONL history file, and supports `/clear`, one-shot `-p` mode and an offline `--mock` mode that exercises the same SSE parser. Cold start is 5.86 ms from a 137 KiB binary.

<img src="docs/screenshots/mu/mu-terminal.png" width="900" alt="mu terminal session: one-shot mock stream, interactive /ring and /clear">

*One-shot mock stream, then interactive `/ring` and `/clear`.*

[Read the mu README →](ai-agents/mu/README.md)

---

##### macos-computer-use — Accessibility + CoreGraphics automation CLI

> `macos-computer-use` drives a real Mac from the command line: it enumerates windows, captures screenshots, and moves the pointer, types text, presses keys, scrolls and reads or writes the clipboard through the system Accessibility and CoreGraphics APIs. A ~123 KiB binary that starts in 11.4 ms, it typed a 110-character document into TextEdit at 313 chars/s — the saved document is the capture on the right.

<img src="docs/screenshots/macos-computer-use/cli-terminal.png" width="900" alt="macos-computer-use CLI exercising permissions, windows, clipboard and screenshots">

*CLI: permissions, windows, clipboard, screenshot.*

<img src="docs/screenshots/macos-computer-use/textedit-typed.png" width="900" alt="TextEdit scratch document typed, saved and captured by macos-computer-use">

*The TextEdit scratch document typed and saved by the CLI, captured back as a screenshot.*

[Read the macos-computer-use README →](ai-agents/macos-computer-use/README.md)

---

##### cplus-anything — LLM porting skill + checker + differential harness

> `cplus-anything` is a porting kit for moving code from Python, JavaScript, TypeScript, Ruby, Go or Rust to idiomatic C+: an LLM `SKILL.md`, a deterministic 45-rule hazard scanner that emits a portable checklist, and a differential harness that proves the port behaves identically to the original. Its scanner chews through 120 files and 2,520 lines in 23 ms.

<img src="docs/screenshots/cplus-anything/cplus-anything-terminal.png" width="900" alt="cplus-anything safety checker output and differential test run">

*Checker output and the differential test run.*

[Read the cplus-anything README →](ai-agents/cplus-anything/README.md)

---

#### apps-desktop

##### smoo — minimal native text editor

> `smoo` is a tiny native macOS text editor whose document is a piece table backed by a paged arena: the original file stays immutable, inserts append to 64 KiB add-buffer chunks and deletes just split pieces. The AppKit window hosts a real `NSTextView` with open/save, 64-deep undo/redo and a live status bar; the selftest — including a 150 KB insert and a byte-exact round-trip — runs in 5.4 ms.

<img src="docs/screenshots/smoo/smoo-editor.png" width="900" alt="smoo native macOS text editor window editing a sample file">

*The editor window with a sample file open.*

[Read the smoo README →](apps-desktop/smoo/README.md)

---

##### red-browser — tiny native browser

> `red-browser` is a native macOS browser in a 79 KB binary: AppKit window chrome with back/forward, an address bar and a built-in start page, plus a `WKWebView` doing the rendering. With no polling loops or timers, it idles at 0.0 % CPU and opens its window in 357 ms.

<img src="docs/screenshots/red-browser/red-browser-start.png" width="900" alt="red-browser native AppKit browser showing its start page">

*The built-in start page.*

<img src="docs/screenshots/red-browser/red-browser-local.png" width="900" alt="red-browser rendering a local HTML page in WebKit">

*A local page rendered by WebKit.*

[Read the red-browser README →](apps-desktop/red-browser/README.md)

---

##### macos-launcher — Spotlight-style fuzzy hotkey launcher

> `macos-launcher` is a Spotlight-style launcher summoned by a Carbon global hotkey (`⌥Space`): it indexes every app in `/Applications`, `/System/Applications` and `~/Applications` into a contiguous pool, then fuzzy-matches from prefix buckets in 3.5 µs per query. Type a few letters, press Return, and the selected app launches.

<img src="docs/screenshots/macos-launcher/macos-launcher-query.png" width="900" alt="macos-launcher AppKit panel with the fuzzy query chr showing matching applications">

*The fuzzy query “chr” over installed applications.*

[Read the macos-launcher README →](apps-desktop/macos-launcher/README.md)

---

##### theos-reader — fast memory-mapped reader

> `theos-reader` memory-maps the whole text file, builds a paged line index for O(1) random access to any line, and lays out each frame's visible rows into an arena it resets every frame — 0.200 µs per 42-row frame, 210M rows/s. Scroll, jump chapters with `n`/`p`, and search case-insensitively with a live highlight in the AppKit window.

<img src="docs/screenshots/theos-reader/theos-reader.png" width="900" alt="theos-reader reading the sample book">

*The sample book, first page.*

<img src="docs/screenshots/theos-reader/theos-reader-search.png" width="900" alt="theos-reader search highlight for the query fuzzy">

*Search highlight for “fuzzy”.*

[Read the theos-reader README →](apps-desktop/theos-reader/README.md)

---

##### sewing-pattern — cloth constraint solver and pattern layout tool

> `sewing-pattern` is a cloth solver living entirely in a fixed 2 MiB arena: 384 particles and 1,418 constraints in Structure-of-Arrays layout, stepped at a fixed 1/60 s with zero allocation per step. Drag the gold control points in the live preview, press `G` for a gust, and export the pattern to SVG or JSON — it simulates 86x realtime.

<img src="docs/screenshots/sewing-pattern/sewing-pattern.png" width="900" alt="sewing-pattern cloth simulation preview at rest">

*The settled cloth mesh.*

<img src="docs/screenshots/sewing-pattern/sewing-pattern-gust.png" width="900" alt="sewing-pattern cloth simulation after applying a gust">

*The same cloth after a gust (G).*

[Read the sewing-pattern README →](apps-desktop/sewing-pattern/README.md)

---

#### games-3d

##### doom-cplus — Doom-style software raycaster

> `doom-cplus` is a Doom-style software raycaster: DDA rays against a 24×24 arena with four procedural wall textures, distance fog, billboard enemies and a fixed 1/60 s game step shared by the playable window and a deterministic headless mode. It renders 960×600 frames at 180–185 fps on software alone.

<img src="docs/screenshots/doom-cplus/doom-gameplay.png" width="900" alt="doom-cplus Doom-style raycaster gameplay window">

*Gameplay in the native macOS window.*

[Read the doom-cplus README →](games-3d/doom-cplus/README.md)

---

##### raylib-cplus — raylib C ABI bindings + three demos

> `raylib-cplus` wraps raylib's C ABI in zero-cost `static inline` bindings plus RAII `cleanup` guards that release resources on every exit path. One binary carries three demos: an Intel 8080 emulator running at 83.8M instructions/s, an 8-track step sequencer synthesizing at 692x realtime, and a Mandelbrot renderer at 19.2M px/s.

<img src="docs/screenshots/raylib-cplus/raylib-cplus-demos.png" width="900" alt="raylib-cplus demos window: 8080 emulator, step sequencer and Mandelbrot renderer">

*The three demos in one window.*

[Read the raylib-cplus README →](games-3d/raylib-cplus/README.md)

---

##### last-drop — 3D arena game with three bosses

> `last-drop` is a pseudo-3D raycaster arena game: a seeded 32×32 arena of pillars and textured walls, three bosses fought in sequence — the WARDEN and the LANCER among them — particle bursts, and a procedural audio track synthesized from gameplay events. It holds 142–194 fps at 960×600 while every sprite is depth-sorted per frame.

<img src="docs/screenshots/last-drop/last-drop-warden.png" width="900" alt="last-drop 3D arena game, WARDEN boss fight">

*The WARDEN boss fight.*

<img src="docs/screenshots/last-drop/last-drop-boss2.png" width="900" alt="last-drop 3D arena game, LANCER boss fight">

*The LANCER boss fight.*

[Read the last-drop README →](games-3d/last-drop/README.md)

---

##### formula-cplus — procedural racing game with five circuits

> `formula-cplus` generates five closed circuits from track-segment lists and races twenty cars around them with flat SoA physics, a top-down software renderer with kerbs, centreline dashes, a minimap and a leaderboard. A fixed 1/60 s step runs 257–300 rendered frames per second and 6M car-steps per second.

<img src="docs/screenshots/formula-cplus/formula-race.png" width="900" alt="formula-cplus procedural racing game on one of its five circuits">

*A 20-car race on a procedural circuit.*

[Read the formula-cplus README →](games-3d/formula-cplus/README.md)

---

##### marrow-diorama — voxel / diorama sandbox

> `marrow-diorama` builds a 64×32×24 voxel world from a seed, meshes its eight chunks into bump arenas, and renders it with a per-pixel voxel DDA raytracer so every block placed or removed shows up immediately. A full chunk rebuild takes 1.35 ms, and 144,000 primary rays per frame run at 30–33 fps on software.

<img src="docs/screenshots/marrow-diorama/marrow-diorama.png" width="900" alt="marrow-diorama voxel diorama rendered with a DDA raytracer">

*The voxel diorama sandbox.*

[Read the marrow-diorama README →](games-3d/marrow-diorama/README.md)

---

##### crow-flock — boids flock simulation, native + wasm

> `crow-flock` simulates 2,048 boids with classic Reynolds separation, alignment and cohesion, accelerated by a spatial hash grid carved from a reusable frame arena — 953k boid-steps/s at 2.15 ms per frame, 4.1x faster than the naive O(N²) path and 24.9x faster than Python. The same core also ships as `flock.wasm`, running in Node at 246 steps/s.

<img src="docs/screenshots/crow-flock/crow-flock.png" width="900" alt="crow-flock boids flock simulation window with 2048 simulated birds">

*2,048 boids on the native macOS window (the same core builds to `flock.wasm`).*

[Read the crow-flock README →](games-3d/crow-flock/README.md)


## Apps and games moved from the C+ compiler repository

These projects live here now (and are gone from `haseeb-heaven/c-plus`); each has its own build script, tests, benchmark and screenshots.

### cawk (cli-devtools)

AWK core: Blood bawk 0.1.3 port. See the [cawk README](cli-devtools/cawk/README.md).

![cawk terminal session running an AWK aggregation and version check](docs/screenshots/cawk/session.png)

### cjq (cli-devtools)

JSON query tool: Blood bjq 0.1.2 port. See the [cjq README](cli-devtools/cjq/README.md).

![cjq terminal session querying JSON with jq-style filters](docs/screenshots/cjq/session.png)

### ctools (cli-devtools)

Drop-in PATH shims and aliases: Blood blood-tools 0.2.1 port. See the [ctools README](cli-devtools/ctools/README.md).

![ctools terminal session initializing zsh aliases, writing shims and printing status JSON](docs/screenshots/ctools/session.png)

### cgrep (cli-devtools)

Code searcher: Blood bgrep 0.1.9 port. See the [cgrep README](cli-devtools/cgrep/README.md).

![cgrep terminal session searching a fixture tree](docs/screenshots/cgrep/session.png)

### cfd (cli-devtools)

File finder: Blood bfd 0.1.5 port. See the [cfd README](cli-devtools/cfd/README.md).

![cfd terminal session finding files by type and literal pattern](docs/screenshots/cfd/session.png)

### cdu (cli-devtools)

Disk-usage analyzer: Blood bdu 0.1.3 port. See the [cdu README](cli-devtools/cdu/README.md).

![cdu terminal session reporting apparent sizes](docs/screenshots/cdu/session.png)

### cedit (apps-desktop)

SDL3 Markdown editor with source/split/preview, highlighting, outline and HTML export. See the [cedit README](apps-desktop/cedit/README.md).

![cedit split view with highlighted Markdown source, preview and heading outline](docs/screenshots/cedit/split.png)

### nuklear-gui (apps-desktop)

Real Nuklear GUI application on SDL3. See the [nuklear-gui README](apps-desktop/nuklear-gui/README.md).

![Nuklear GUI window with buttons, slider, checkbox and text field](docs/screenshots/nuklear-gui/nuklear_gui.png)

### microui (apps-desktop)

microui calculator and notes GUI on SDL3. See the [microui README](apps-desktop/microui/README.md).

![microui immediate-mode GUI window rendered with SDL3](docs/screenshots/microui/microui.png)

### olive-demo (apps-desktop)

olive.c 2D software renderer still frames and SDL3 demo. See the [olive-demo README](apps-desktop/olive-demo/README.md).

![olive.c software-rendered 2D triangle frame](docs/screenshots/olive-demo/frame.png)

### stb-demos (apps-desktop)

stb image and TrueType text demos. See the [stb-demos README](apps-desktop/stb-demos/README.md).

![stb_image plasma demo rendered to PNG](docs/screenshots/stb-demos/stb_image_plasma.png)

### calculator (apps-desktop)

Expression calculator: CLI, ANSI TUI and Nuklear GUI. See the [calculator README](apps-desktop/calculator/README.md).

![Nuklear calculator GUI after 2+3*4 = 14](docs/screenshots/calculator/calculator_gui.png)

### media-proofs (apps-desktop)

image, text, audio and video C+ media proofs. See the [media-proofs README](apps-desktop/media-proofs/README.md).

![TrueType text rasterised by stdlib/text.hp](docs/screenshots/media-proofs/text_proof.png)

### doom-bloom (games-3d)

DOOM (shareware episode 1) engine port of BLOOM with SDL3 host. See the [doom-bloom README](games-3d/doom-bloom/README.md).

![doom-bloom engine rendering a DOOM map frame](docs/screenshots/doom-bloom/doom.png)

### snake (games-3d)

SDL3 Snake game with audio. See the [snake README](games-3d/snake/README.md).

![Snake game running in an SDL3 window](docs/screenshots/snake/snake_gui.png)

### maze-3d (games-3d)

raylib first-person 3D maze game. See the [maze-3d README](games-3d/maze-3d/README.md).

![Maze 3D first-person corridor with exit cube](docs/screenshots/maze-3d/maze3d_gui.png)

### tic-tac-toe (games-3d)

CLI tic-tac-toe game. See the [tic-tac-toe README](games-3d/tic-tac-toe/README.md).

![tic-tac-toe proof output](docs/screenshots/tic-tac-toe/session.png)

### pacman (games-3d)

Pac-Man port on sokol (Metal/OpenGL). See the [pacman README](games-3d/pacman/README.md).

![Pac-Man gameplay animation](docs/screenshots/pacman/pacman.gif)

### retro-maze-3d (games-3d)

Retro Maze 3D port on raylib. See the [retro-maze-3d README](games-3d/retro-maze-3d/README.md).

![Retro Maze 3D gameplay animation](docs/screenshots/retro-maze-3d/retro_maze_3d.gif)

### sokol-demos (games-3d)

sokol OpenGL triangle and cube demos. See the [sokol-demos README](games-3d/sokol-demos/README.md).

![sokol cube demo rendered through OpenGL](docs/screenshots/sokol-demos/sokol_cube.png)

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
