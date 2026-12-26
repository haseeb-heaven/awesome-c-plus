#!/usr/bin/env python3
"""Render the GitHub release body from the workflow's built-project lists.

The release title/body and the attached assets drifted apart when the body was
hand-written; the workflow now regenerates the body from what it actually
built so the counts always match the asset list.
"""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read_list(path):
    if not path.is_file():
        return None
    return [l.strip() for l in path.read_text().splitlines() if l.strip()]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", required=True)
    ap.add_argument("--artifacts", required=True)
    ap.add_argument("--matrix", default=str(ROOT / "scripts" / "release-matrix.json"))
    args = ap.parse_args()

    matrix = json.loads(Path(args.matrix).read_text())
    art = Path(args.artifacts)
    platforms = [
        ("macos-arm64", "macOS arm64", "release-macos-arm64"),
        ("linux-x86_64", "Linux x86_64", "release-linux-x86_64"),
    ]

    total = set()
    lines = [f"# C+ Showcase {args.tag}", ""]
    for tag, label, folder in platforms:
        built = read_list(art / folder / "build" / "release" / f"built-{tag}.txt")
        if built is None:
            lines.append(f"## {label}")
            lines.append("")
            lines.append("_Build job did not produce a project list._")
            lines.append("")
            continue
        total.update(built)
        excluded = sorted(matrix.get(tag, {}).get("excluded", {}))
        lines.append(f"## {label} — {len(built)} binaries")
        lines.append("")
        lines.append("Built: " + (", ".join(f"`{p}`" for p in built) if built else "_none_"))
        lines.append("")
        if excluded:
            lines.append(
                f"Not built on this platform ({len(excluded)}): "
                + ", ".join(f"`{p}`" for p in excluded)
            )
            lines.append("")
    lines.append("## Assets")
    lines.append("")
    lines.append(
        "Each binary ships as `<project>-<platform>.tar.gz` (executable bit preserved). "
        "Checksums: `SHA256SUMS.txt`, `SHA256SUMS-macos-arm64.txt`, `SHA256SUMS-linux-x86_64.txt`."
    )
    lines.append("")
    print("\n".join(lines))


if __name__ == "__main__":
    main()
