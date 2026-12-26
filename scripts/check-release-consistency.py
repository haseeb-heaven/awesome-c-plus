#!/usr/bin/env python3
"""Release and README consistency gate.

Checks that the root README agrees with the repository and with the published
GitHub release:

  * every project folder with a build.sh is linked from README.md
  * the README "Projects: N" badge matches the project count
  * every releases/download/<tag>/<asset> link in README.md exists in the
    release's asset list
  * the per-platform binary counts stated in README.md match the asset list

Exit code is non-zero on any mismatch. Works offline for repository-only
checks; pass --assets-json or --release-tag (needs gh + GH_TOKEN) for the
live release checks.
"""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
README = ROOT / "README.md"
NON_PROJECTS = {"apps/demos", "apps/tools", "games/common"}


def project_dirs():
    found = []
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
                found.append(d.name)
    return found


def load_assets(args):
    if args.assets_json:
        data = json.loads(Path(args.assets_json).read_text())
        if isinstance(data, dict):
            return [a["name"] for a in data.get("assets", [])]
        return list(data)
    if args.release_tag:
        tag = args.release_tag
        if tag == "auto":
            m = re.search(r"releases/tag/([^/)\s]+)", README.read_text())
            if not m:
                raise SystemExit("README.md has no releases/tag/<tag> link")
            tag = m.group(1)
        cmd = [
            "gh", "release", "view", tag,
            "-R", args.repo, "--json", "assets",
        ]
        out = subprocess.run(cmd, capture_output=True, text=True)
        if out.returncode != 0:
            raise SystemExit(f"failed to read release {args.release_tag}: {out.stderr.strip()}")
        return [a["name"] for a in json.loads(out.stdout)["assets"]]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--assets-json", help="JSON file with release assets (list or {assets:[...]})")
    ap.add_argument("--release-tag", help="GitHub release tag to query with gh")
    ap.add_argument("--repo", default="haseeb-heaven/awesome-c-plus")
    args = ap.parse_args()

    readme = README.read_text()
    problems = []

    # 1. Every project is linked from the README.
    projects = project_dirs()
    for name in projects:
        if f"apps/{name}/README.md" not in readme and f"games/{name}/README.md" not in readme:
            problems.append(f"project {name} is not linked from README.md")

    # 2. Project count badge.
    m = re.search(r"img\.shields\.io/badge/projects-(\d+)-", readme)
    if not m:
        problems.append("README.md has no projects-<N> badge")
    elif int(m.group(1)) != len(projects):
        problems.append(
            f"README projects badge says {m.group(1)}, repo has {len(projects)} projects"
        )

    # 3. Release links resolve against the asset list.
    assets = load_assets(args)
    if assets is not None:
        asset_set = set(assets)
        links = re.findall(
            r"https://github\.com/[^/\s)]+/[^/\s)]+/releases/download/[^/\s)]+/([^/\s)#?]+)",
            readme,
        )
        missing = sorted({a for a in links if a not in asset_set})
        for name in missing:
            problems.append(f"README release link points at missing asset: {name}")

        # 4. Stated per-platform binary counts.
        def count(suffix):
            # Demo binaries (A_hello ... P_std_library) are not projects.
            return sum(
                1
                for a in assets
                if a.endswith(suffix) and not re.match(r"^[A-Z]_", a)
            )

        macos = count("-macos-arm64.tar.gz")
        linux = count("-linux-x86_64.tar.gz")
        for label, actual in (("macOS arm64", macos), ("Linux x86_64", linux)):
            for pat in (
                rf"(\d+)\s+{re.escape(label)}\s+binaries",
                rf"(\d+)\s+{re.escape(label)}\s+projects",
            ):
                for num in re.findall(pat, readme):
                    if int(num) != actual:
                        problems.append(
                            f"README says {num} {label} binaries, release has {actual}"
                        )
        expected_claims = {
            "macOS arm64 binaries": macos,
            "Linux x86_64 binaries": linux,
        }
        for header, actual in expected_claims.items():
            mm = re.search(
                rf"\|\s*{re.escape(header)}\s*\((\d+)\)\s*\|", readme
            )
            if mm and int(mm.group(1)) != actual:
                problems.append(
                    f"README table says ({mm.group(1)}) {header}, release has {actual}"
                )

    for p in problems:
        print(f"FAIL {p}", file=sys.stderr)
    if problems:
        print(f"{len(problems)} release consistency problem(s)", file=sys.stderr)
        return 1
    print(
        f"release consistency OK: {len(projects)} projects linked"
        + (f", {len(assets)} release assets" if assets is not None else "")
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
