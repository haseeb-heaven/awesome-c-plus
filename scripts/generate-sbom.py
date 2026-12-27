#!/usr/bin/env python3
"""Generate a CycloneDX 1.5 SBOM and a dependency licence inventory.

The showcase has no lockfiles: most third-party dependencies are system
libraries linked by a project's ``build.sh`` and headers included by its
sources. This script discovers every project (apps/* and games/* with a
``build.sh``), detects the external libraries each project uses from its build
scripts and source includes, attaches the declared licence from a small
catalogue, and emits:

  * docs/sbom.cdx.json                          (CycloneDX 1.5 JSON)
  * docs/audit/DEPENDENCY_LICENCE_INVENTORY.md  (human-readable inventory)

Usage:
  scripts/generate-sbom.py                 # write both files
  scripts/generate-sbom.py --check         # exit 1 when on-disk files are stale
  scripts/generate-sbom.py --stdout        # print the SBOM to stdout, write nothing

Only the Python standard library is used so the script runs on any CI runner.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import uuid
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SBOM_PATH = ROOT / "docs" / "sbom.cdx.json"
LICENCE_PATH = ROOT / "docs" / "audit" / "DEPENDENCY_LICENCE_INVENTORY.md"
NON_PROJECTS = {"apps/demos", "apps/tools", "games/common"}
SOURCE_EXTENSIONS = {".cp", ".hp", ".h", ".m", ".c", ".sh", ".ps1"}

# Third-party components the showcase links or consumes. ``patterns`` are
# matched case-insensitively against each project's build scripts and source
# files; ``source_patterns`` only need to match a source include/reference.
CATALOGUE = [
    {
        "key": "sdl3",
        "name": "SDL3",
        "version": "3",
        "type": "library",
        "supplier": "libsdl-org",
        "licences": [{"id": "Zlib"}],
        "purl": "pkg:github/libsdl-org/SDL@release-3.2.x",
        "url": "https://github.com/libsdl-org/SDL",
        "usage": "Window, input, audio and renderer backend for desktop apps and games",
        "patterns": [r"\bsdl3\b", r"-lsdl3\b", r"sdl3/sdl\.h"],
    },
    {
        "key": "openssl",
        "name": "OpenSSL",
        "version": "3",
        "type": "library",
        "supplier": "OpenSSL Software Foundation",
        "licences": [{"id": "Apache-2.0"}],
        "purl": "pkg:github/openssl/openssl@openssl-3.5",
        "url": "https://github.com/openssl/openssl",
        "usage": "TLS, hashing and crypto primitives (libcrypto/libssl)",
        "patterns": [r"openssl/", r"\bopenssl@3\b", r"-lssl\b", r"-lcrypto\b"],
    },
    {
        "key": "zlib",
        "name": "zlib",
        "version": "1.3",
        "type": "library",
        "supplier": "Mark Adler / zlib contributors",
        "licences": [{"id": "Zlib"}],
        "purl": "pkg:github/madler/zlib@v1.3.1",
        "url": "https://github.com/madler/zlib",
        "usage": "DEFLATE compression and gzip streams",
        "patterns": [r"<zlib\.h>", r"\bzlib\.h\b", r"\bzlib\b", r"-lz\b"],
    },
    {
        "key": "libcurl",
        "name": "libcurl",
        "version": "8",
        "type": "library",
        "supplier": "Daniel Stenberg / curl contributors",
        "licences": [{"id": "curl"}],
        "purl": "pkg:github/curl/curl",
        "url": "https://github.com/curl/curl",
        "usage": "HTTP(S) client transfers",
        "patterns": [r"curl/curl\.h", r"\blibcurl\b", r"-lcurl\b"],
    },
    {
        "key": "miniaudio",
        "name": "miniaudio",
        "version": "0.11",
        "type": "library",
        "supplier": "mackron",
        "licences": [{"id": "MIT-0"}, {"id": "Unlicense"}],
        "purl": "pkg:github/mackron/miniaudio",
        "url": "https://github.com/mackron/miniaudio",
        "usage": "Audio playback, capture and decoding (WAV/FLAC/MP3)",
        "patterns": [r"\bminiaudio\b", r"miniaudio\.h"],
    },
    {
        "key": "stb",
        "name": "stb (stb_image, stb_image_write, stb_truetype)",
        "version": "unversioned header snapshot",
        "type": "library",
        "supplier": "Sean Barrett / stb contributors",
        "licences": [{"id": "MIT"}, {"name": "Public Domain (dual choice)"}],
        "purl": "pkg:github/nothings/stb",
        "url": "https://github.com/nothings/stb",
        "usage": "Image codecs and TrueType glyph rasterisation",
        "patterns": [r"stb_image", r"stb_truetype"],
    },
    {
        "key": "sqlite3",
        "name": "SQLite",
        "version": "3",
        "type": "library",
        "supplier": "SQLite Consortium",
        "licences": [{"name": "Public Domain (SQLite blessing)"}],
        "purl": "pkg:github/sqlite/sqlite",
        "url": "https://www.sqlite.org/",
        "usage": "System libsqlite3 linked by cdbstudio",
        "patterns": [r"sqlite3\.h", r"-lsqlite3\b"],
    },
]

# Non-library payloads shipped in the tree.
DATA_COMPONENTS = [
    {
        "key": "doom-shareware-wad",
        "name": "DOOM shareware episode data (doom1.wad)",
        "version": "shareware episode 1",
        "type": "data",
        "supplier": "id Software",
        "licences": [{"name": "DOOM Shareware License (id Software, non-OSI)"}],
        "url": "https://github.com/haseeb-heaven/awesome-c-plus/blob/develop/web/wasm/doom1.wad",
        "usage": "Shareware WAD bundled for the browser DOOM demo (web/wasm/doom1.wad)",
        "path": "web/wasm/doom1.wad",
        "projects": ["doom-cplus"],
    },
]

LICENSE_ID_BY_TEXT = [
    ("GNU GENERAL PUBLIC LICENSE", "GPL-2.0-only", "GPL-2.0"),
    ("MIT License", "MIT", "MIT"),
    ("Apache License", "Apache-2.0", "Apache 2.0"),
]


def run_git(*args: str) -> str:
    try:
        out = subprocess.run(
            ["git", *args], cwd=ROOT, capture_output=True, text=True, check=False
        )
        return out.stdout.strip()
    except OSError:
        return ""


def repository_commit() -> str:
    return os.environ.get("GITHUB_SHA") or run_git("rev-parse", "--short=12", "HEAD") or "unknown"


def repository_timestamp() -> str:
    epoch = os.environ.get("SOURCE_DATE_EPOCH")
    if epoch and epoch.isdigit():
        return datetime.fromtimestamp(int(epoch), tz=timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    iso = run_git("log", "-1", "--format=%cI")
    if iso:
        return iso
    return datetime.now(tz=timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def compiler_version() -> str:
    text = (ROOT / "scripts" / "bootstrap-toolchain.sh").read_text()
    m = re.search(r'CPLUS_VERSION="?\$\{CPLUS_VERSION:-([^"}]+)\}?"?', text)
    if m:
        return m.group(1).lstrip("v")
    return "unknown"


def project_dirs() -> list[Path]:
    found: list[Path] = []
    for group in ("apps", "games"):
        base = ROOT / group
        if not base.is_dir():
            continue
        for d in sorted(base.iterdir()):
            if not d.is_dir() or d.name.startswith("."):
                continue
            if f"{group}/{d.name}" in NON_PROJECTS:
                continue
            if (d / "build.sh").is_file():
                found.append(d)
    return found


def project_licence(project: Path) -> tuple[str, str]:
    licence_file = None
    for name in ("LICENSE", "LICENSE.md", "LICENSE.txt", "COPYING"):
        candidate = project / name
        if candidate.is_file():
            licence_file = candidate
            break
    if licence_file is None:
        return "MIT", "Root LICENSE (MIT)"
    head = licence_file.read_text(errors="replace")[:2000]
    for needle, spdx, short in LICENSE_ID_BY_TEXT:
        if needle in head:
            return spdx, licence_file.relative_to(ROOT).as_posix()
    return "NOASSERTION", licence_file.relative_to(ROOT).as_posix()


def project_text(project: Path) -> str:
    chunks: list[str] = []
    for name in ("build.sh", "build.ps1", "README.md"):
        p = project / name
        if p.is_file():
            chunks.append(p.read_text(errors="replace"))
    src = project / "src"
    if src.is_dir():
        for p in sorted(src.rglob("*")):
            if p.is_file() and p.suffix in SOURCE_EXTENSIONS:
                chunks.append(p.read_text(errors="replace"))
    return "\n".join(chunks)


def detect_components(project: Path) -> list[dict]:
    text = project_text(project)
    found = []
    for comp in CATALOGUE:
        if any(re.search(pat, text, re.IGNORECASE) for pat in comp["patterns"]):
            found.append(comp)
    return found


def bom_ref(comp: dict) -> str:
    return f"component:{comp['key']}"


def build_sbom() -> tuple[dict, list[dict]]:
    projects = project_dirs()
    project_rows = []
    usage: dict[str, list[str]] = {}
    for project in projects:
        spdx, licence_source = project_licence(project)
        deps = detect_components(project)
        row = {
            "name": project.name,
            "path": project.relative_to(ROOT).as_posix(),
            "licence": spdx,
            "licence_source": licence_source,
            "dependencies": [c["key"] for c in deps],
        }
        project_rows.append(row)
        for c in deps:
            usage.setdefault(c["key"], []).append(project.name)

    root_ref = "awesome-c-plus"
    components: list[dict] = []
    dependencies: list[dict] = []

    for row in project_rows:
        comp = {
            "type": "application",
            "bom-ref": f"project:{row['name']}",
            "name": row["name"],
            "version": compiler_version(),
            "licenses": [{"license": {"id": row["licence"]}}]
            if row["licence"] != "NOASSERTION"
            else [],
            "properties": [
                {"name": "cplus:path", "value": row["path"]},
                {"name": "cplus:licence-source", "value": row["licence_source"]},
            ],
        }
        components.append(comp)
        dep_refs = [bom_ref(c) for c in CATALOGUE if c["key"] in row["dependencies"]]
        dep_refs.append("component:cplus-sdk")
        dependencies.append({"ref": comp["bom-ref"], "dependsOn": sorted(dep_refs)})

    for comp in CATALOGUE:
        if comp["key"] not in usage:
            continue
        components.append(
            {
                "type": comp["type"],
                "bom-ref": bom_ref(comp),
                "name": comp["name"],
                "version": comp["version"],
                "supplier": {"name": comp["supplier"]},
                "licenses": [{"license": lic} for lic in comp["licences"]],
                "purl": comp["purl"],
                "externalReferences": [{"type": "website", "url": comp["url"]}],
                "properties": [
                    {"name": "cplus:usage", "value": comp["usage"]},
                    {"name": "cplus:used-by-count", "value": str(len(usage[comp["key"]]))},
                    {"name": "cplus:used-by", "value": ", ".join(sorted(usage[comp["key"]]))},
                ],
            }
        )

    for data_comp in DATA_COMPONENTS:
        path = ROOT / data_comp["path"]
        if not path.is_file():
            continue
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        components.append(
            {
                "type": data_comp["type"],
                "bom-ref": bom_ref(data_comp),
                "name": data_comp["name"],
                "version": data_comp["version"],
                "supplier": {"name": data_comp["supplier"]},
                "licenses": [{"license": lic} for lic in data_comp["licences"]],
                "hashes": [{"alg": "SHA-256", "content": digest}],
                "externalReferences": [{"type": "distribution", "url": data_comp["url"]}],
                "properties": [{"name": "cplus:path", "value": data_comp["path"]}],
            }
        )
        for proj_name in data_comp["projects"]:
            target = f"project:{proj_name}"
            for dep in dependencies:
                if dep["ref"] == target:
                    dep["dependsOn"].append(bom_ref(data_comp))
                    dep["dependsOn"].sort()

    cplus_version = compiler_version()
    components.append(
        {
            "type": "application",
            "bom-ref": "component:cplus-sdk",
            "name": "C+ compiler and SDK (c+)",
            "version": cplus_version,
            "supplier": {"name": "Haseeb Mir"},
            "licenses": [{"license": {"id": "MIT"}}],
            "purl": f"pkg:github/haseeb-heaven/c-plus@v{cplus_version}",
            "externalReferences": [
                {"type": "website", "url": "https://github.com/haseeb-heaven/c-plus"}
            ],
            "properties": [{"name": "cplus:role", "value": "build toolchain pinned by scripts/bootstrap-toolchain.sh"}],
        }
    )

    components.sort(key=lambda c: c["bom-ref"])
    dependencies.sort(key=lambda d: d["ref"])
    dependencies.insert(
        0,
        {
            "ref": root_ref,
            "dependsOn": sorted([f"project:{p['name']}" for p in project_rows] + ["component:cplus-sdk"]),
        },
    )

    canonical = json.dumps(
        {"components": components, "dependencies": dependencies}, sort_keys=True
    ).encode()
    serial = uuid.uuid5(uuid.NAMESPACE_URL, hashlib.sha256(canonical).hexdigest())

    sbom = {
        "bomFormat": "CycloneDX",
        "specVersion": "1.5",
        "serialNumber": f"urn:uuid:{serial}",
        "version": 1,
        "metadata": {
            "timestamp": repository_timestamp(),
            "tools": {
                "components": [
                    {
                        "type": "application",
                        "name": "generate-sbom.py",
                        "version": "1.0.0",
                    }
                ]
            },
            "component": {
                "type": "application",
                "bom-ref": root_ref,
                "name": "awesome-c-plus",
                "version": repository_commit(),
                "licenses": [{"license": {"id": "MIT"}}],
                "externalReferences": [
                    {"type": "vcs", "url": "https://github.com/haseeb-heaven/awesome-c-plus"}
                ],
            },
            "properties": [
                {"name": "cplus:compiler-version", "value": cplus_version},
                {"name": "cplus:project-count", "value": str(len(project_rows))},
                {"name": "cplus:licence-note", "value": "MIT unless noted; games/doom-cplus is GPL-2.0-only"},
            ],
        },
        "components": components,
        "dependencies": dependencies,
    }
    return sbom, project_rows


def licence_inventory(sbom: dict, project_rows: list[dict]) -> str:
    projects = project_rows
    non_mit = [p for p in projects if p["licence"] != "MIT"]
    component_by_key = {c["key"]: c for c in CATALOGUE}

    lines: list[str] = []
    lines.append("# Dependency and licence inventory")
    lines.append("")
    lines.append(
        "Generated by [`scripts/generate-sbom.py`](../../scripts/generate-sbom.py) from the "
        "build scripts and source includes of every project. Do not edit by hand; re-run:"
    )
    lines.append("")
    lines.append("```sh")
    lines.append("scripts/generate-sbom.py")
    lines.append("```")
    lines.append("")
    lines.append(f"- Projects inventoried: **{len(projects)}**")
    lines.append(
        f"- Repository licence: **MIT** (root `LICENSE`), except `games/doom-cplus` (**GPL-2.0-only**, "
        "see `games/doom-cplus/LICENSE` and `NOTICE`)."
    )
    lines.append(
        "- Machine-readable SBOM: [`docs/sbom.cdx.json`](../sbom.cdx.json) (CycloneDX 1.5)."
    )
    lines.append(
        f"- C+ compiler pin: **{compiler_version()}** (pinned and checksum-verified in "
        "`scripts/bootstrap-toolchain.sh`)."
    )
    lines.append("")

    lines.append("## Third-party components")
    lines.append("")
    lines.append("| Component | Version | Licence | Source | Used by |")
    lines.append("| --- | --- | --- | --- | ---: |")
    usage = {
        key: sum(1 for p in projects if key in p["dependencies"])
        for key in component_by_key
    }
    for key in sorted(usage):
        comp = component_by_key[key]
        if usage[key] == 0:
            continue
        licence = "; ".join(l.get("id") or l.get("name", "") for l in comp["licences"])
        lines.append(
            f"| {comp['name']} | {comp['version']} | {licence} | <{comp['url']}> | {usage[key]} |"
        )
    for data_comp in DATA_COMPONENTS:
        if (ROOT / data_comp["path"]).is_file():
            licence = "; ".join(l.get("id") or l.get("name", "") for l in data_comp["licences"])
            lines.append(
                f"| {data_comp['name']} | {data_comp['version']} | {licence} | `{data_comp['path']}` | "
                f"{len(data_comp['projects'])} |"
            )
    lines.append(
        f"| C+ compiler and SDK (c+) | {compiler_version()} | MIT | "
        "<https://github.com/haseeb-heaven/c-plus> | all |"
    )
    lines.append("")

    lines.append("## Components per project")
    lines.append("")
    lines.append("| Project | Licence | External dependencies |")
    lines.append("| --- | --- | --- |")
    for row in projects:
        deps = ", ".join(component_by_key[k]["name"].split(" (")[0] for k in row["dependencies"]) or "—"
        lines.append(f"| `{row['path']}` | {row['licence']} | {deps} |")
    lines.append("")

    lines.append("## Projects under a non-MIT licence")
    lines.append("")
    if non_mit:
        for row in non_mit:
            lines.append(
                f"- `{row['path']}` — **{row['licence']}** ({row['licence_source']}). "
                "Its sources and release binary are distributed under that licence."
            )
    else:
        lines.append("- None.")
    lines.append("")

    lines.append("## Non-software assets")
    lines.append("")
    for data_comp in DATA_COMPONENTS:
        p = ROOT / data_comp["path"]
        if p.is_file():
            size = p.stat().st_size
            lines.append(
                f"- `{data_comp['path']}` ({size:,} bytes) — {data_comp['name']}, "
                f"© {data_comp['supplier']}; {data_comp['licences'][0].get('name')}. "
                f"{data_comp['usage']}."
            )
    lines.append("")
    lines.append(
        "The root `README.md` and `CONTRIBUTING.md` state "
        "\"MIT unless noted\"; this inventory is the authoritative per-project list."
    )
    lines.append("")
    return "\n".join(lines)


def normalize_for_check(text: str) -> dict:
    data = json.loads(text)
    data.pop("serialNumber", None)
    data.get("metadata", {}).pop("timestamp", None)
    comp_meta = data.get("metadata", {}).get("component", {})
    comp_meta.pop("version", None)
    return data


def safe_output_path(raw: str) -> Path:
    """Resolve an output path and refuse anything outside the repository."""
    candidate = Path(raw)
    resolved = (candidate if candidate.is_absolute() else ROOT / candidate).resolve()
    if resolved != ROOT and ROOT not in resolved.parents:
        raise SystemExit(f"refusing to write outside the repository: {raw}")
    return resolved


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--output", default=str(SBOM_PATH), help="CycloneDX JSON output path (inside the repo)")
    ap.add_argument("--licence-output", default=str(LICENCE_PATH), help="licence inventory markdown path (inside the repo)")
    ap.add_argument("--check", action="store_true", help="verify committed files match a fresh generation")
    ap.add_argument("--stdout", action="store_true", help="print the SBOM JSON to stdout and write nothing")
    args = ap.parse_args()

    sbom, project_rows = build_sbom()
    sbom_text = json.dumps(sbom, indent=2, ensure_ascii=False) + "\n"
    licence_text = licence_inventory(sbom, project_rows)
    out = safe_output_path(args.output)
    lic_out = safe_output_path(args.licence_output)

    if args.stdout:
        sys.stdout.write(sbom_text)
        return 0

    if args.check:
        changed = []
        for path, expected, is_json in (
            (out, sbom_text, True),
            (lic_out, licence_text, False),
        ):
            if not path.is_file():
                changed.append(f"missing: {path.relative_to(ROOT)}")
                continue
            current = path.read_text()
            if is_json:
                same = normalize_for_check(current) == normalize_for_check(expected)
            else:
                same = current == expected
            if not same:
                changed.append(f"stale: {path.relative_to(ROOT)}")
        if changed:
            for line in changed:
                print(line, file=sys.stderr)
            print("run scripts/generate-sbom.py and commit the result", file=sys.stderr)
            return 1
        print(f"SBOM and licence inventory are up to date ({len(project_rows)} projects)")
        return 0

    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(sbom_text)

    lic_out.parent.mkdir(parents=True, exist_ok=True)
    lic_out.write_text(licence_text)

    print(f"wrote {out.relative_to(ROOT)}")
    print(f"wrote {lic_out.relative_to(ROOT)}")
    print(
        f"{len(project_rows)} projects, {sum(1 for c in sbom['components'] if c['type'] == 'library')} third-party libraries"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
