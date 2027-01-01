#!/usr/bin/env python3
"""Generate web/showcase/demos.js for the C+ showcase gallery.

The gallery has two sources of entries:

* the showcase projects in this repository (games/ and apps/) — entries with a `wasm` id
  run in the browser through web/index.html (?app=<id>); the rest are
  marked native-only with their real build/run command;
* the runnable C+ example gallery carried over from the c-plus site
  (web/showcase/cplus-examples.json) — its browser entries run in the
  c-plus WASM playground (?example=<id>).

Run from the repository root:  python3 web/showcase/generate_showcase.py
"""
from __future__ import annotations

import json
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHOWCASE_DIR = Path(__file__).resolve().parent
SHOTS_DIR = SHOWCASE_DIR / "shots"
DATA_FILE = SHOWCASE_DIR / "cplus-examples.json"
OUT = SHOWCASE_DIR / "demos.js"
REPO_URL = "https://github.com/haseeb-heaven/awesome-c-plus/blob/develop/"

# Showcase projects: one card per project in this repository.  A project with
# a `wasm` id has a real module under web/wasm/<id>.wasm and runs in the
# browser player; every other project is native-only and says why.
PROJECTS = [
    {
        "id": "doom-cplus",
        "name": "doom-cplus",
        "category": "Games 3D",
        "summary": "The real DOOM Episode 1 (shareware) in Modern C+, ported from R44VC0RP/bloom: 320x200 software renderer, all nine maps, monsters, weapons, automap and FM-synth audio.",
        "dir": "games/doom-cplus",
        "wasm": "doom",
        "screenshot": "docs/screenshots/doom-cplus/doom-e1m1-gameplay.png",
        "run": "cd games/doom-cplus && ./build.sh && ./bin/doom-cplus --wad /path/to/doom1.wad",
    },
    {
        "id": "formula-cplus",
        "name": "formula-cplus",
        "category": "Games 3D",
        "summary": "Formula Blood in 3D, running in the browser: the Modern C+ port compiled to WebAssembly — five B-L-O-O-D circuits, 20 cars from 10 teams, chase camera, pit stops and a software 3D renderer.",
        "dir": "games/formula-cplus",
        "wasm": "formula",
        "screenshot": "docs/screenshots/formula-cplus/formula-bastion.png",
        "run": "cd games/formula-cplus && ./build.sh && ./bin/formula-cplus --circuit 0 --laps 3",
    },
    {
        "id": "snake-gui",
        "name": "snake",
        "category": "Games",
        "summary": "Classic grid snake in Modern C+: eat, grow, avoid walls and your own tail, with WebAudio eat/crash tones.",
        "dir": "games/snake",
        "wasm": "snake",
        "screenshot": "games/snake/snake-wasm.png",
        "run": "cd games/snake && ./build.sh && ./bin/snake",
    },
    {
        "id": "maze3d-gui",
        "name": "maze-3d",
        "category": "Games",
        "summary": "First-person 16x16 maze in Modern C+: software raycaster shared by the SDL3 window and the WASM build.",
        "dir": "games/maze-3d",
        "wasm": "maze-3d",
        "screenshot": "games/maze-3d/maze3d-wasm.png",
        "run": "cd games/maze-3d && ./build.sh && ./bin/maze-3d",
    },
    {
        "id": "retro-maze-3d",
        "name": "retro-maze-3d",
        "category": "Games",
        "summary": "GameBoy-green first-person maze with title menu, minimap, stamina and a 300 s run to the exit beacon.",
        "dir": "games/retro-maze-3d",
        "wasm": "retro-maze-3d",
        "screenshot": "games/retro-maze-3d/retro-maze-wasm.png",
        "run": "cd games/retro-maze-3d && ./build.sh && ./bin/retro-maze-3d",
    },
    {
        "id": "pacman",
        "name": "pacman",
        "category": "Games",
        "summary": "Faithful Modern C+ port of floooh/pacman.c: arcade 28x31 maze with wall collisions and cornering, ghost house, tunnel, Blinky/Pinky/Inky/Clyde AI, scatter/chase timers, frightened ghosts, fruit, lives and levels.",
        "dir": "games/pacman",
        "wasm": "pacman",
        "screenshot": "games/pacman/pacman-wasm.png",
        "run": "cd games/pacman && ./build.sh && ./bin/pacman",
    },
    {
        "id": "neon-breakout",
        "name": "neon-breakout",
        "category": "Games",
        "summary": "Neon Breakout ported from awesome-goose to Modern C+: 800x600 arena, 6x10 neon brick grid with two armored rows, angle-based paddle bounce, combo scoring, ball trail and spark bursts — the same core drives the SDL3 window and the browser canvas.",
        "dir": "games/neon-breakout",
        "wasm": "neon-breakout",
        "screenshot": "docs/screenshots/neon-breakout/neon-breakout-wasm.png",
        "run": "cd games/neon-breakout && ./build.sh && ./bin/neon-breakout",
    },
    {
        "id": "sky-dash",
        "name": "sky-dash",
        "category": "Games",
        "summary": "Sky Dash ported from awesome-goose to Modern C+: endless synthwave rooftop runner with double jump, slide, drones, lasers, coins, energy shield, scarf trail and a parallax skyline — shared core for SDL3 and WebAssembly.",
        "dir": "games/sky-dash",
        "wasm": "sky-dash",
        "screenshot": "docs/screenshots/sky-dash/sky-dash-wasm.png",
        "run": "cd games/sky-dash && ./build.sh && ./bin/sky-dash",
    },
    {
        "id": "super-goose",
        "name": "super-goose",
        "category": "Games",
        "summary": "Super Goose Bros ported from awesome-goose to Modern C+: four 112x15 tile worlds, flagpoles, checkpoints, pipes, ? blocks, the Golden Feather power-up, patrolling foes and stomp bounces — shared core for SDL3 and WebAssembly.",
        "dir": "games/super-goose",
        "wasm": "super-goose",
        "screenshot": "docs/screenshots/super-goose/super-goose-wasm.png",
        "run": "cd games/super-goose && ./build.sh && ./bin/super-goose",
    },
    {
        "id": "voxel-runner",
        "name": "voxel-runner",
        "category": "Games 3D",
        "summary": "Voxel Runner ported from awesome-goose to Modern C+: 3D endless cyber-highway with three lanes, jump gravity, monoliths, barriers and golden pickups; the desktop build draws it with OpenGL 3.3 and the WebAssembly build uses a software rasteriser with the same mesh, lighting and fog.",
        "dir": "games/voxel-runner",
        "wasm": "voxel-runner",
        "screenshot": "docs/screenshots/voxel-runner/voxel-runner-wasm.png",
        "run": "cd games/voxel-runner && ./build.sh && ./bin/voxel-runner",
    },
    {
        "id": "tic-tac-toe-gui",
        "name": "tic-tac-toe",
        "category": "Games",
        "summary": "Tic-tac-toe as a drawn board game in Modern C+: animated X and O strokes, mouse hover and click-to-play, arrow-key cursor, deterministic Easy / Medium / Impossible (perfect minimax) AI and a wins / draws / losses scoreboard — the same core drives the SDL3 window.",
        "dir": "apps/tic-tac-toe",
        "wasm": "tic-tac-toe",
        "screenshot": "docs/screenshots/tic-tac-toe/tic-tac-toe-gui.png",
        "run": "cd apps/tic-tac-toe && ./build.sh && ./bin/tic-tac-toe",
    },
    {
        "id": "uq",
        "name": "uq",
        "category": "CLI & devtools",
        "summary": "Zero-dependency YAML / JSON / XML / TOML converter with dotted-path queries.",
        "dir": "apps/uq",
        "wasm": "uq",
        "screenshot": "docs/screenshots/uq/session.png",
        "run": "cd apps/uq && ./build.sh && ./bin/uq --help",
    },
    {
        "id": "cpip",
        "name": "cpip",
        "category": "CLI & devtools",
        "summary": "Fast pip-like wheel installer with RECORD SHA-256 verification and an installed manifest.",
        "dir": "apps/cpip",
        "wasm": "cpip",
        "screenshot": "docs/screenshots/cpip/session.png",
        "run": "cd apps/cpip && ./build.sh && ./bin/cpip --help",
    },
    {
        "id": "devbox",
        "name": "devbox",
        "category": "CLI & devtools",
        "summary": "Developer Swiss-army CLI (port of Goose devbox) running in the browser: RFC 9562 UUIDv4/UUIDv7, secure passwords, base64, the 64-bit Goose hash and file stats.",
        "dir": "apps/devbox",
        "wasm": "devbox",
        "screenshot": "docs/screenshots/devbox/demo.png",
        "run": "cd apps/devbox && ./build.sh && ./bin/devbox --help",
    },
    {
        "id": "sysbench",
        "name": "sysbench",
        "category": "CLI & devtools",
        "summary": "CPU & memory micro-benchmark suite (port of Goose sysbench) running in wasm: prime sieve, Mandelbrot, quicksort, memory hash, ANSI report and --json.",
        "dir": "apps/sysbench",
        "wasm": "sysbench",
        "screenshot": "docs/screenshots/sysbench/quick.png",
        "run": "cd apps/sysbench && ./build.sh && ./bin/sysbench --quick",
    },
    {
        "id": "sysmon",
        "name": "sysmon",
        "category": "CLI & devtools",
        "summary": "Real-time terminal system monitor (port of Goose sysmon) running in the browser: the live TUI renders CPU sparkline, RAM/swap, disks and process table from a simulated wasm-sandbox telemetry feed, and the same binary runs --once and --ansi-dump.",
        "dir": "apps/sysmon",
        "wasm": "sysmon",
        "screenshot": "docs/screenshots/sysmon/live.png",
        "run": "cd apps/sysmon && ./build.sh && ./bin/sysmon",
    },
    {
        "id": "catatui",
        "name": "catatui",
        "category": "CLI & devtools",
        "summary": "Terminal UI toolkit with a double-buffered cell grid and minimal SGR diff renders.",
        "dir": "apps/catatui",
        "screenshot": "docs/screenshots/catatui/dashboard.png",
        "reason": "Interactive full-screen terminal demo; uses the native terminal directly.",
        "run": "cd apps/catatui && ./run.sh",
    },
    {
        "id": "cvi",
        "name": "cvi",
        "category": "CLI & devtools",
        "summary": "Vim-inspired modal terminal editor: normal/insert/visual/command modes, motions, operators + text objects, registers, marks, undo/redo, search/substitute, macros, buffers, splits and syntax highlighting.",
        "dir": "apps/cvi",
        "screenshot": "docs/screenshots/cvi/main.png",
        "reason": "Interactive terminal editor; runs natively on ANSI terminals.",
        "run": "cd apps/cvi && ./build.sh && ./bin/cvi apps/cvi/samples/tour.cp",
    },
    {
        "id": "ctmux",
        "name": "ctmux",
        "category": "CLI & devtools",
        "summary": "Terminal multiplexer: sessions, windows, split panes, a PTY per pane, scrollback with copy mode and search, detach/attach.",
        "dir": "apps/ctmux",
        "screenshot": "docs/screenshots/ctmux/two-panes.png",
        "reason": "Interactive full-screen terminal multiplexer driven by a real keyboard and PTY.",
        "run": "cd apps/ctmux && ./run.sh",
    },
    {
        "id": "chtop",
        "name": "chtop",
        "category": "CLI & devtools",
        "summary": "Interactive process monitor: live CPU/RSS/threads table, sort, tree view, filter, thread view and signal menu (libproc on macOS, /proc on Linux).",
        "dir": "apps/chtop",
        "screenshot": "docs/screenshots/chtop/chtop-main.png",
        "reason": "Interactive full-screen terminal monitor; the snapshot/JSON modes are CLI-scriptable.",
        "run": "cd apps/chtop && ./run.sh",
    },
    {
        "id": "cpython",
        "name": "cpython",
        "category": "Compilers & infra",
        "summary": "Zero-copy Python 3 lexer and parser producing JSON, S-expressions, tokens or stats.",
        "dir": "apps/cpython",
        "wasm": "cpython",
        "screenshot": "docs/screenshots/cpython/ast-output.png",
        "run": "cd apps/cpython && ./build.sh && ./bin/cpython --stats demo.py",
    },
    {
        "id": "cmc",
        "name": "cmc",
        "category": "CLI & devtools",
        "summary": "Midnight Commander-style dual-pane file manager: panels, viewer, editor, archive browsing, copy / move / mkdir / delete.",
        "dir": "apps/cmc",
        "screenshot": "docs/screenshots/cmc/panels.png",
        "reason": "Interactive full-screen terminal TUI; uses the native terminal directly.",
        "run": "cd apps/cmc && ./run.sh",
    },
    {
        "id": "cplusdb",
        "name": "cplusdb",
        "category": "Compilers & infra",
        "summary": "Single-file Git-style database with branches, diffs, three-way merges and restore.",
        "dir": "apps/cplusdb",
        "wasm": "cplusdb",
        "screenshot": "docs/screenshots/cplusdb/session.png",
        "run": "cd apps/cplusdb && ./build.sh && ./bin/cplusdb db.cdb init",
    },
    {
        "id": "rivet-actors",
        "name": "rivet-actors",
        "category": "Compilers & infra",
        "summary": "Durable realtime actor runtime with message and recovery benchmarks.",
        "dir": "apps/rivet-actors",
        "screenshot": "docs/screenshots/rivet-actors/session.png",
        "reason": "Runs a native actor runtime over sockets and durable storage.",
        "run": "cd apps/rivet-actors && ./build.sh",
    },
    {
        "id": "cprometheus",
        "name": "cprometheus",
        "category": "Compilers & infra",
        "summary": "Prometheus-compatible collector: scrapes endpoints, in-memory TSDB, PromQL subset, HTTP API and web UI.",
        "dir": "apps/cprometheus",
        "screenshot": "docs/screenshots/cprometheus/webui.png",
        "reason": "Runs a local scrape server and query engine; the browser sandbox has no network server.",
        "run": "cd apps/cprometheus && ./build.sh",
    },
    {
        "id": "stillroom-backend",
        "name": "stillroom-backend",
        "category": "Compilers & infra",
        "summary": "Minimal HTTP server with a tiny binary and flat RSS under post-benchmark load.",
        "dir": "apps/stillroom-backend",
        "screenshot": "docs/screenshots/stillroom-backend/routes.png",
        "reason": "Serves HTTP on a real socket; the browser sandbox has no network server.",
        "run": "cd apps/stillroom-backend && ./build.sh",
    },
    {
        "id": "cmemcached",
        "name": "cmemcached",
        "category": "Compilers & infra",
        "summary": "memcached-compatible in-memory cache server: text protocol (set/add/replace/append/prepend/cas, get/gets, delete, incr/decr, touch, stats), expiry, slab-like accounting and LRU eviction.",
        "dir": "apps/cmemcached",
        "screenshot": "docs/screenshots/cmemcached/cmemcached-session.png",
        "reason": "Serves the memcached text protocol on a real TCP socket; the browser sandbox has no network server.",
        "run": "cd apps/cmemcached && ./build.sh && ./bin/cmemcached -p 11211",
    },
    {
        "id": "mu",
        "name": "mu",
        "category": "AI agents",
        "summary": "Thin LLM chat CLI with HTTP/SSE streaming, context ring buffer and a mock mode for offline runs.",
        "dir": "apps/mu",
        "wasm": "mu",
        "screenshot": "docs/screenshots/mu/mu-terminal.png",
        "run": "cd apps/mu && ./build.sh && ./bin/mu --help",
    },
    {
        "id": "macos-computer-use",
        "name": "macos-computer-use",
        "category": "AI agents",
        "summary": "macOS Accessibility and CoreGraphics automation CLI: list windows, click, type, screenshot.",
        "dir": "apps/macos-computer-use",
        "screenshot": "docs/screenshots/macos-computer-use/cli-terminal.png",
        "reason": "Uses macOS Accessibility and CoreGraphics frameworks; macOS-only native tool.",
        "run": "cd apps/macos-computer-use && ./build.sh",
    },
    {
        "id": "cplus-anything",
        "name": "cplus-anything",
        "category": "AI agents",
        "summary": "LLM porting skill: scripts and SKILL.md for translating code into idiomatic C+.",
        "dir": "apps/cplus-anything",
        "screenshot": "docs/screenshots/cplus-anything/cplus-anything-terminal.png",
        "reason": "Prompt and script skill for an external coding agent; not a browser program.",
        "run": "open apps/cplus-anything/SKILL.md",
    },
    {
        "id": "cplus-browser-agent",
        "name": "cplus-browser-agent",
        "category": "CLI & devtools",
        "summary": "Headless browser and static scraper in Modern C+, ported from Blood blood-browser: HTTP/1.1 fetch, HTML parser, CSS cascade, layout and paint, PNG screenshot, and text / links / metadata / markdown extraction. Measured 1.5x slower than upstream blood-browser on 14 local pages while shipping a 34x smaller binary.",
        "dir": "apps/cplus-browser-agent",
        "reason": "Native C+ CLI binary with no WASM build; run it from a terminal.",
        "run": "cd apps/cplus-browser-agent && ./build.sh && ./bin/cplus-browser-agent html https://example.com",
    },
    {
        "id": "cplus-browser",
        "name": "cplus-browser",
        "category": "CLI & devtools",
        "summary": "Tiny browser engine in Modern C+, ported from Falco: HTML parser, CSS cascade, layout (block/inline/flex/grid/table/float), software canvas, SVG, fonts, JS and HTTP — headless PNG render plus an interactive window.",
        "dir": "apps/cplus-browser",
        "screenshot": "docs/screenshots/cplus-browser/fixture-render.png",
        "reason": "Native C+ CLI binary with no WASM build; run it from a terminal.",
        "run": "cd apps/cplus-browser && ./build.sh && ./bin/cplus-browser render https://example.com -o page.png",
    },
    {
        "id": "cody",
        "name": "cody",
        "category": "Desktop apps",
        "summary": "Cody, a code editor in Modern C+, running in the browser as WebAssembly: the same editor core as the native SDL3 build — a piece-table document, grouped undo/redo, literal and regex find & replace, syntax highlighting for six languages, line operations (comment, indent, duplicate, move, delete, trim), indent detection and bracket matching.",
        "dir": "apps/cody",
        "wasm": "cody",
        "screenshot": "docs/screenshots/cody/cody-browser.png",
        "run": "cd apps/cody && ./build.sh && ./bin/cody",
    },
    {
        "id": "code-editor",
        "name": "code-editor",
        "category": "Desktop apps",
        "summary": "The GTK4 + GtkSourceView code editor from apps/code-editor, with its Modern C+ core compiled to WebAssembly: tabs for C+, Python, JavaScript, JSON, Markdown and shell files, live syntax colours, find & replace with match case, go-to-line, undo/redo, light/dark themes and save-to-download.",
        "dir": "apps/code-editor",
        "wasm": "code-editor",
        "screenshot": "docs/screenshots/code-editor/browser.png",
        "run": "cd apps/code-editor && ./build.sh && ./bin/code-editor samples/welcome.cp",
    },
    {
        "id": "cdbstudio",
        "name": "cdbstudio",
        "category": "Desktop apps",
        "summary": "Desktop database studio for SQLite and CSV: browse tables, run SQL, edit rows, schema/DDL, export CSV/JSON, query history.",
        "dir": "apps/cdbstudio",
        "screenshot": "docs/screenshots/cdbstudio/cdbstudio-live-window.png",
        "reason": "Native SDL3 desktop window; no browser build.",
        "run": "cd apps/cdbstudio && ./build.sh && ./bin/cdbstudio --db data.db",
    },
    {
        "id": "cbrowser",
        "name": "cbrowser",
        "category": "Desktop apps",
        "summary": "Native AppKit + WebKit browser with a tiny idle footprint.",
        "dir": "apps/cbrowser",
        "screenshot": "docs/screenshots/cbrowser/cbrowser-start.png",
        "reason": "Native AppKit + WebKit window; macOS-only desktop app.",
        "run": "cd apps/cbrowser && ./build.sh && ./bin/cbrowser",
    },
    {
        "id": "macos-launcher",
        "name": "macos-launcher",
        "category": "Desktop apps",
        "summary": "Fuzzy hotkey application launcher for macOS.",
        "dir": "apps/macos-launcher",
        "screenshot": "docs/screenshots/macos-launcher/macos-launcher-query.png",
        "reason": "Global hotkey and AppKit window; macOS-only desktop app.",
        "run": "cd apps/macos-launcher && ./build.sh",
    },
    {
        "id": "theos-reader",
        "name": "theos-reader",
        "category": "Desktop apps",
        "summary": "Memory-mapped reading app for Theos Study Bible with sustained scroll performance.",
        "dir": "apps/theos-reader",
        "screenshot": "docs/screenshots/theos-reader/theos-reader.png",
        "reason": "Native AppKit window and memory-mapped book data; desktop app.",
        "run": "cd apps/theos-reader && ./build.sh",
    },
    {
        "id": "calculator",
        "name": "calculator",
        "category": "Desktop apps",
        "summary": "Goose calculator ported to Modern C+: colour-coded button grid, chained arithmetic, decimals, % conversion, +/- sign toggle, backspace and division-by-zero recovery — the same C+ UI toolkit and app code as the SDL3 desktop window, rendered in the browser.",
        "dir": "apps/calculator",
        "wasm": "calculator",
        "screenshot": "docs/screenshots/calculator/calculator.png",
        "run": "cd apps/calculator && ./build.sh && ./bin/calculator",
    },
    {
        "id": "pomodoro",
        "name": "pomodoro",
        "category": "Desktop apps",
        "summary": "Goose focus timer & stopwatch ported to Modern C+: Focus 25:00, Short 05:00, Long 15:00 and Stopwatch modes, anti-aliased progress ring, session counter and a WebAudio completion chime in the browser.",
        "dir": "apps/pomodoro",
        "wasm": "pomodoro",
        "screenshot": "docs/screenshots/pomodoro/pomodoro.png",
        "run": "cd apps/pomodoro && ./build.sh && ./bin/pomodoro",
    },
    {
        "id": "e-journal",
        "name": "e-journal",
        "category": "Desktop apps",
        "summary": "Goose local-first journal ported to Modern C+: two-pane notebook with search, tag pills, four themes, undo multi-line editor with word counts, create/edit/save/duplicate/delete and JSON persistence (saved to browser localStorage in the wasm build).",
        "dir": "apps/e-journal",
        "wasm": "e-journal",
        "screenshot": "docs/screenshots/e-journal/e-journal.png",
        "run": "cd apps/e-journal && ./build.sh && ./bin/e-journal",
    },
    {
        "id": "pixel-studio",
        "name": "pixel-studio",
        "category": "Desktop apps",
        "summary": "Goose pixel-art & sprite studio ported to Modern C+: 16x16/24x24 canvas, brush/eraser/fill/eyedropper, mirror-X, 16-colour palette with RGB sliders, 16-level undo/redo, live preview and PNG/PPM export downloads in the browser.",
        "dir": "apps/pixel-studio",
        "wasm": "pixel-studio",
        "screenshot": "docs/screenshots/pixel-studio/pixel-studio.png",
        "run": "cd apps/pixel-studio && ./build.sh && ./bin/pixel-studio",
    },
    {
        "id": "cgimp",
        "name": "cgimp",
        "category": "Desktop apps",
        "summary": "Layered raster image editor in Modern C+, running in the browser as WebAssembly: brush/pencil/eraser/fill, rect and lasso selections, crop/rotate/flip, gaussian blur, sharpen, grayscale, invert, contrast, brightness, threshold, layers, undo/redo and PNG export. The same editor core drives the native SDL3 window and the wasm canvas.",
        "dir": "apps/cgimp",
        "wasm": "cgimp",
        "screenshot": "docs/screenshots/cgimp/cgimp-browser.png",
        "run": "cd apps/cgimp && ./build.sh && ./bin/cgimp gui samples/landscape.png",
    },
]

EXCLUDED_IDS = {"last-drop"}

CATEGORY_ORDER = [
    "Games 3D",
    "CLI & devtools",
    "Compilers & infra",
    "AI agents",
    "Desktop apps",
    "Games",
    "Olive 2D",
    "Apps",
    "Graphics demos",
    "SafeLibs",
    "C+ STL",
    "Modern C ports",
]


def copy_shot(source: str) -> str:
    path = ROOT / source
    if not path.exists():
        raise FileNotFoundError("showcase screenshot missing: " + source)
    target = SHOTS_DIR / path.name
    target.parent.mkdir(parents=True, exist_ok=True)
    if not target.exists() or target.stat().st_size != path.stat().st_size:
        shutil.copyfile(path, target)
    return "shots/" + target.name


def main() -> int:
    entries = []

    for project in PROJECTS:
        if project["id"] in EXCLUDED_IDS:
            continue
        entry = {
            "id": project["id"],
            "name": project["name"],
            "category": project["category"],
            "summary": project["summary"],
            "source": project["dir"],
            "sourceUrl": REPO_URL + project["dir"] + "/README.md",
            "run": project["run"],
            "mode": "browser" if project.get("wasm") else "local",
        }
        if project.get("screenshot"):
            entry["screenshot"] = copy_shot(project["screenshot"])
        if project.get("wasm"):
            entry["wasm"] = project["wasm"]
        else:
            entry["reason"] = project.get("reason") or "Native-only build."
        entries.append(entry)

    project_ids = {project["id"] for project in PROJECTS}
    for carried in json.loads(DATA_FILE.read_text(encoding="utf-8")):
        if carried.get("id") in project_ids or carried.get("id") in EXCLUDED_IDS:
            continue
        entry = dict(carried)
        entry["origin"] = "c-plus"
        entries.append(entry)

    entries.sort(
        key=lambda item: (
            CATEGORY_ORDER.index(item["category"]) if item["category"] in CATEGORY_ORDER else 99,
            item["name"].lower(),
        )
    )
    payload = json.dumps(entries, indent=2)
    OUT.write_text(
        "/* Generated by web/showcase/generate_showcase.py - do not edit by hand. */\n"
        "window.CPLUS_DEMOS = " + payload + ";\n",
        encoding="utf-8",
    )
    print(
        "showcase: %d entries (%d browser, %d native-only)"
        % (
            len(entries),
            sum(1 for item in entries if item["mode"] == "browser"),
            sum(1 for item in entries if item["mode"] == "local"),
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
