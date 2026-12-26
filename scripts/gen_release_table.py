#!/usr/bin/env python3
"""Refresh the README download table from the live GitHub release asset list.

Requires an authenticated `gh` CLI (or GH_TOKEN in the environment). The table
between <!-- release-table:start --> and <!-- release-table:end --> in README.md
is replaced; every link is derived from an asset that actually exists.

Usage:
    python3 scripts/gen_release_table.py            # tag defaults to v1.0.0
    python3 scripts/gen_release_table.py --tag v1.0.1
    python3 scripts/gen_release_table.py --check    # exit 1 if README is stale
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
README = os.path.join(ROOT, "README.md")
REPO = "haseeb-heaven/awesome-c-plus"
START = "<!-- release-table:start -->"
END = "<!-- release-table:end -->"


def gh_assets(tag):
    result = subprocess.run(
        ["gh", "release", "view", tag, "-R", REPO, "--json", "assets,url,publishedAt"],
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        raise SystemExit(f"gh release view failed: {result.stderr.strip()}")
    return json.loads(result.stdout)


def render(tag):
    meta = gh_assets(tag)
    names = sorted(asset["name"] for asset in meta["assets"])
    base = f"https://github.com/{REPO}/releases/download/{tag}"
    macos = [n for n in names if n.endswith("-macos-arm64.tar.gz")]
    linux = [n for n in names if n.endswith("-linux-x86_64.tar.gz")]
    demos = [n for n in macos if re.match(r"[A-P]_", n)]
    apps_macos = [n for n in macos if n not in demos]
    others = [n for n in names if not n.endswith((".tar.gz", "-macos-arm64.tar.gz"))]
    checksums = [n for n in names if n.startswith("SHA256SUMS")]

    def link(name):
        label = name
        for suffix in ("-macos-arm64.tar.gz", "-linux-x86_64.tar.gz"):
            if label.endswith(suffix):
                label = label[: -len(suffix)]
        return f"[{label}]({base}/{name})"

    lines = [START]
    lines.append(f"| Attached to [{tag}]({meta['url']}) | Assets |")
    lines.append("| --- | --- |")
    lines.append(f"| macOS arm64 project binaries ({len(apps_macos)}) | {' · '.join(link(n) for n in apps_macos)} |")
    lines.append(f"| macOS arm64 demo binaries ({len(demos)}) | {len(demos)} language demos (`A_hello` … `P_std_library`) |")
    lines.append(f"| Linux x86_64 binaries ({len(linux)}) | {' · '.join(link(n) for n in linux)} |")
    if checksums:
        lines.append(f"| Checksums | {' · '.join(f'[{n}]({base}/{n})' for n in checksums)} — SHA-256 for every asset |")
    note = " · ".join(n for n in others if n not in checksums)
    if note:
        lines.append(f"| Other files | {note} |")
    lines.append(END)
    return "\n".join(lines)


def main():
    tag = "v1.0.0"
    if "--tag" in sys.argv:
        tag = sys.argv[sys.argv.index("--tag") + 1]
    table = render(tag)
    text = open(README, encoding="utf-8").read()
    if START not in text or END not in text:
        raise SystemExit("README.md has no release-table markers")
    updated = re.sub(re.escape(START) + r".*?" + re.escape(END), lambda _: table, text, flags=re.S)
    if "--check" in sys.argv:
        if updated != text:
            print("README release table is stale; run python3 scripts/gen_release_table.py", file=sys.stderr)
            sys.exit(1)
        print("README release table is up to date")
        return
    open(README, "w", encoding="utf-8").write(updated)
    print(f"updated README release table for {tag}")


if __name__ == "__main__":
    main()
