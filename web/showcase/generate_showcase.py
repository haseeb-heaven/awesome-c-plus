#!/usr/bin/env python3
"""Generate web/showcase/demos.js for the C+ showcase gallery.

The gallery has two sources of entries:

* the showcase projects in this repository (games-3d/, cli-devtools/,
  compilers-infra/, ai-agents/, apps-desktop/) — entries with a `wasm` id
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
        "summary": "Doom-style raycaster with a software renderer, billboard enemies, hitscan shooting and a HUD.",
        "dir": "games-3d/doom-cplus",
        "wasm": "doom",
        "screenshot": "docs/screenshots/doom-cplus/doom-gameplay.png",
        "run": "cd games-3d/doom-cplus && ./build.sh && ./bin/doom-cplus",
    },
    {
        "id": "last-drop",
        "name": "last-drop",
        "category": "Games 3D",
        "summary": "Three-boss arena shooter in a procedurally generated vault with a column renderer and particle bursts.",
        "dir": "games-3d/last-drop",
        "wasm": "last-drop",
        "screenshot": "docs/screenshots/last-drop/last-drop-boss2.png",
        "run": "cd games-3d/last-drop && ./build.sh && ./bin/last-drop",
    },
    {
        "id": "formula-cplus",
        "name": "formula-cplus",
        "category": "Games 3D",
        "summary": "Procedural open-wheel racing game with 5 circuits and 20-car physics.",
        "dir": "games-3d/formula-cplus",
        "wasm": "formula",
        "screenshot": "docs/screenshots/formula-cplus/formula-race.png",
        "run": "cd games-3d/formula-cplus && ./build.sh && ./bin/formula-cplus --circuit 0 --laps 3",
    },
    {
        "id": "marrow-diorama",
        "name": "marrow-diorama",
        "category": "Games 3D",
        "summary": "Voxel diorama sandbox with chunk meshing in a bump arena and a software raycast upscaled into the frame.",
        "dir": "games-3d/marrow-diorama",
        "wasm": "marrow",
        "screenshot": "docs/screenshots/marrow-diorama/marrow-diorama.png",
        "run": "cd games-3d/marrow-diorama && ./build.sh && ./bin/marrow-diorama",
    },
    {
        "id": "crow-flock",
        "name": "crow-flock",
        "category": "Games 3D",
        "summary": "2048 boids flocking through a spatial-hash grid carved from a per-frame bump arena.",
        "dir": "games-3d/crow-flock",
        "wasm": "crow-flock",
        "screenshot": "docs/screenshots/crow-flock/crow-flock.png",
        "run": "cd games-3d/crow-flock && ./build.sh && ./bin/crow-flock",
    },
    {
        "id": "raylib-cplus",
        "name": "raylib-cplus",
        "category": "Games 3D",
        "summary": "raylib C ABI bindings and demos: 8080 emulator, step sequencer and mandelbrot.",
        "dir": "games-3d/raylib-cplus",
        "screenshot": "docs/screenshots/raylib-cplus/raylib-cplus-demos.png",
        "reason": "Links the native raylib C ABI; raylib has no freestanding wasm build in this showcase.",
        "run": "cd games-3d/raylib-cplus && ./build.sh",
    },
    {
        "id": "uq",
        "name": "uq",
        "category": "CLI & devtools",
        "summary": "Zero-dependency YAML / JSON / XML / TOML converter with dotted-path queries.",
        "dir": "cli-devtools/uq",
        "wasm": "uq",
        "screenshot": "docs/screenshots/uq/session.png",
        "run": "cd cli-devtools/uq && ./build.sh && ./bin/uq --help",
    },
    {
        "id": "cpip",
        "name": "cpip",
        "category": "CLI & devtools",
        "summary": "Fast pip-like wheel installer with RECORD SHA-256 verification and an installed manifest.",
        "dir": "cli-devtools/cpip",
        "wasm": "cpip",
        "screenshot": "docs/screenshots/cpip/session.png",
        "run": "cd cli-devtools/cpip && ./build.sh && ./bin/cpip --help",
    },
    {
        "id": "catatui",
        "name": "catatui",
        "category": "CLI & devtools",
        "summary": "Terminal UI toolkit with a double-buffered cell grid and minimal SGR diff renders.",
        "dir": "cli-devtools/catatui",
        "screenshot": "docs/screenshots/catatui/dashboard.png",
        "reason": "Interactive full-screen terminal demo; uses the native terminal directly.",
        "run": "cd cli-devtools/catatui && ./run.sh",
    },
    {
        "id": "python-parser",
        "name": "python-parser",
        "category": "Compilers & infra",
        "summary": "Zero-copy Python 3 lexer and parser producing JSON, S-expressions, tokens or stats.",
        "dir": "compilers-infra/python-parser",
        "wasm": "python-parser",
        "screenshot": "docs/screenshots/python-parser/ast-output.png",
        "run": "cd compilers-infra/python-parser && ./build.sh && ./bin/python-parser --stats demo.py",
    },
    {
        "id": "cplusdb",
        "name": "cplusdb",
        "category": "Compilers & infra",
        "summary": "Single-file Git-style database with branches, diffs, three-way merges and restore.",
        "dir": "compilers-infra/cplusdb",
        "wasm": "cplusdb",
        "screenshot": "docs/screenshots/cplusdb/session.png",
        "run": "cd compilers-infra/cplusdb && ./build.sh && ./bin/cplusdb db.cdb init",
    },
    {
        "id": "rivet-actors",
        "name": "rivet-actors",
        "category": "Compilers & infra",
        "summary": "Durable realtime actor runtime with message and recovery benchmarks.",
        "dir": "compilers-infra/rivet-actors",
        "screenshot": "docs/screenshots/rivet-actors/session.png",
        "reason": "Runs a native actor runtime over sockets and durable storage.",
        "run": "cd compilers-infra/rivet-actors && ./build.sh",
    },
    {
        "id": "stillroom-backend",
        "name": "stillroom-backend",
        "category": "Compilers & infra",
        "summary": "Minimal HTTP server with a tiny binary and flat RSS under post-benchmark load.",
        "dir": "compilers-infra/stillroom-backend",
        "screenshot": "docs/screenshots/stillroom-backend/routes.png",
        "reason": "Serves HTTP on a real socket; the browser sandbox has no network server.",
        "run": "cd compilers-infra/stillroom-backend && ./build.sh",
    },
    {
        "id": "mu",
        "name": "mu",
        "category": "AI agents",
        "summary": "Thin LLM chat CLI with HTTP/SSE streaming, context ring buffer and a mock mode for offline runs.",
        "dir": "ai-agents/mu",
        "wasm": "mu",
        "screenshot": "docs/screenshots/mu/mu-terminal.png",
        "run": "cd ai-agents/mu && ./build.sh && ./bin/mu --help",
    },
    {
        "id": "macos-computer-use",
        "name": "macos-computer-use",
        "category": "AI agents",
        "summary": "macOS Accessibility and CoreGraphics automation CLI: list windows, click, type, screenshot.",
        "dir": "ai-agents/macos-computer-use",
        "screenshot": "docs/screenshots/macos-computer-use/cli-terminal.png",
        "reason": "Uses macOS Accessibility and CoreGraphics frameworks; macOS-only native tool.",
        "run": "cd ai-agents/macos-computer-use && ./build.sh",
    },
    {
        "id": "cplus-anything",
        "name": "cplus-anything",
        "category": "AI agents",
        "summary": "LLM porting skill: scripts and SKILL.md for translating code into idiomatic C+.",
        "dir": "ai-agents/cplus-anything",
        "screenshot": "docs/screenshots/cplus-anything/cplus-anything-terminal.png",
        "reason": "Prompt and script skill for an external coding agent; not a browser program.",
        "run": "open ai-agents/cplus-anything/SKILL.md",
    },
    {
        "id": "smoo",
        "name": "smoo",
        "category": "Desktop apps",
        "summary": "Minimal native text editor with a piece-table buffer.",
        "dir": "apps-desktop/smoo",
        "screenshot": "docs/screenshots/smoo/smoo-editor.png",
        "reason": "Native AppKit/SDL3 desktop window; no browser build.",
        "run": "cd apps-desktop/smoo && ./build.sh && ./bin/smoo",
    },
    {
        "id": "red-browser",
        "name": "red-browser",
        "category": "Desktop apps",
        "summary": "Native AppKit + WebKit browser with a tiny idle footprint.",
        "dir": "apps-desktop/red-browser",
        "screenshot": "docs/screenshots/red-browser/red-browser-start.png",
        "reason": "Native AppKit + WebKit window; macOS-only desktop app.",
        "run": "cd apps-desktop/red-browser && ./build.sh && ./bin/red-browser",
    },
    {
        "id": "macos-launcher",
        "name": "macos-launcher",
        "category": "Desktop apps",
        "summary": "Fuzzy hotkey application launcher for macOS.",
        "dir": "apps-desktop/macos-launcher",
        "screenshot": "docs/screenshots/macos-launcher/macos-launcher-query.png",
        "reason": "Global hotkey and AppKit window; macOS-only desktop app.",
        "run": "cd apps-desktop/macos-launcher && ./build.sh",
    },
    {
        "id": "theos-reader",
        "name": "theos-reader",
        "category": "Desktop apps",
        "summary": "Memory-mapped reading app for Theos Study Bible with sustained scroll performance.",
        "dir": "apps-desktop/theos-reader",
        "screenshot": "docs/screenshots/theos-reader/theos-reader.png",
        "reason": "Native AppKit window and memory-mapped book data; desktop app.",
        "run": "cd apps-desktop/theos-reader && ./build.sh",
    },
    {
        "id": "sewing-pattern",
        "name": "sewing-pattern",
        "category": "Desktop apps",
        "summary": "Cloth simulation and pattern layout tool.",
        "dir": "apps-desktop/sewing-pattern",
        "screenshot": "docs/screenshots/sewing-pattern/sewing-pattern.png",
        "reason": "Native AppKit window; macOS-only desktop app.",
        "run": "cd apps-desktop/sewing-pattern && ./build.sh",
    },
]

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
        entry = {
            "id": project["id"],
            "name": project["name"],
            "category": project["category"],
            "summary": project["summary"],
            "source": project["dir"],
            "sourceUrl": REPO_URL + project["dir"] + "/README.md",
            "screenshot": copy_shot(project["screenshot"]),
            "run": project["run"],
            "mode": "browser" if project.get("wasm") else "local",
        }
        if project.get("wasm"):
            entry["wasm"] = project["wasm"]
        else:
            entry["reason"] = project.get("reason") or "Native-only build."
        entries.append(entry)

    for carried in json.loads(DATA_FILE.read_text(encoding="utf-8")):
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
