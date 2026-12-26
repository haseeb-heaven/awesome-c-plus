#!/usr/bin/env python3
"""Expected release projects per platform, from scripts/release-matrix.json.

Usage:
  release_projects.py expected --platform linux-x86_64
  release_projects.py excluded --platform linux-x86_64
  release_projects.py all
  release_projects.py check

Projects are every folder under apps/ and games/ that has a build.sh, minus
the shared/non-project folders. Each platform's exclusions are explicit and
carry a reason; the release workflow fails if an expected project is missing.
"""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MATRIX = ROOT / "scripts" / "release-matrix.json"
NON_PROJECTS = {"apps/demos", "apps/tools", "games/common"}
PLATFORMS = ("macos-arm64", "linux-x86_64")


def project_dirs():
    found = []
    for group in ("apps", "games"):
        base = ROOT / group
        if not base.is_dir():
            continue
        for d in sorted(base.iterdir()):
            if not d.is_dir() or d.name.startswith("."):
                continue
            rel = f"{group}/{d.name}"
            if rel in NON_PROJECTS:
                continue
            if (d / "build.sh").is_file():
                found.append(d.name)
    return found


def load_matrix():
    return json.loads(MATRIX.read_text())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("command", choices=("expected", "excluded", "all", "check"))
    ap.add_argument("--platform", choices=PLATFORMS)
    args = ap.parse_args()

    projects = project_dirs()
    matrix = load_matrix()

    if args.command == "all":
        print("\n".join(projects))
        return 0

    if args.command == "check":
        ok = True
        for platform in PLATFORMS:
            if platform not in matrix:
                print(f"release-matrix.json: missing platform {platform}", file=sys.stderr)
                ok = False
                continue
            excluded = matrix[platform].get("excluded", {})
            for name, reason in excluded.items():
                if name not in projects:
                    print(f"{platform}: excluded project {name} does not exist", file=sys.stderr)
                    ok = False
                if not str(reason).strip():
                    print(f"{platform}: exclusion {name} has no reason", file=sys.stderr)
                    ok = False
            expected = [p for p in projects if p not in excluded]
            print(f"{platform}: {len(expected)} expected, {len(excluded)} excluded")
        if ok:
            print(f"all: {len(projects)} projects")
        return 0 if ok else 1

    if not args.platform:
        ap.error("--platform is required")
    excluded = matrix[args.platform].get("excluded", {})
    if args.command == "excluded":
        print("\n".join(sorted(excluded)))
    else:
        print("\n".join(p for p in projects if p not in excluded))
    return 0


if __name__ == "__main__":
    sys.exit(main())
